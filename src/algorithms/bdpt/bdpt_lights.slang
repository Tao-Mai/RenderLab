#ifndef RENDERLAB_BDPT_LIGHTS_SLANG
#define RENDERLAB_BDPT_LIGHTS_SLANG

#include "bdpt_vertex.slang"
#include "Rendering/Lights/EmissiveLightSamplerHelpers.slang"
#include "Rendering/Lights/EnvMapSampler.slang"
#include "Rendering/Lights/LightHelpers.slang"

uint lightCount()
{
    return (USE_ANALYTIC_LIGHTS != 0 ? gScene.getLightCount() : 0u)
        + (USE_EMISSIVE_LIGHTS != 0 ? gScene.lightCollection.getTriangleCount() : 0u) + uint(HAS_ENV);
}

PathVertex selectLight(inout SampleGenerator sg)
{
    PathVertex vertex = {};
    vertex.type = VertexType::Light;
    uint index = min(uint(sampleNext1D(sg) * lightCount()), lightCount() - 1u);
    const uint analyticCount = USE_ANALYTIC_LIGHTS != 0 ? gScene.getLightCount() : 0u;
    const uint triangleCount = USE_EMISSIVE_LIGHTS != 0 ? gScene.lightCollection.getTriangleCount() : 0u;
    if (index < analyticCount)
    {
        vertex.lightIndex = index;
        const LightData light = gScene.getLight(index);
        switch (LightType(light.type))
        {
        case LightType::Point: vertex.lightType = BdptLightType::Point; break;
        case LightType::Directional: vertex.lightType = BdptLightType::Directional; break;
        case LightType::Rect: vertex.lightType = BdptLightType::Rect; break;
        }
    }
    else if (index < analyticCount + triangleCount)
    {
        vertex.lightType = BdptLightType::Emissive;
        vertex.lightIndex = index - analyticCount;
    }
    else
        vertex.lightType = BdptLightType::Environment;

    return vertex;
}

float lightOriginPdf(const PathVertex vertex)
{
    const float choicePdf = 1.0 / float(lightCount());
    switch (vertex.lightType)
    {
    case BdptLightType::Emissive:
        return choicePdf / gScene.lightCollection.getTriangle(vertex.lightIndex).area;
    case BdptLightType::Rect:
        return choicePdf / gScene.getLight(vertex.lightIndex).surfaceArea;
    case BdptLightType::Environment:
        return choicePdf * M_1_4PI;
    case BdptLightType::Point:
    case BdptLightType::Directional:
        return choicePdf;
    default:
        return 0.0;
    }
}

float lightDirectionPdf(const PathVertex vertex, float3 direction)
{
    if (vertex.lightType == BdptLightType::Emissive || vertex.lightType == BdptLightType::Rect)
        return max(0.0, dot(vertex.normalW, direction)) * M_1_PI;
    if (vertex.lightType == BdptLightType::Point)
    {
        const LightData light = gScene.getLight(vertex.lightIndex);
        if (light.cosOpeningAngle == 1.0)
            return 0.0;

        return dot(light.dirW, direction) >= light.cosOpeningAngle
            ? 1.0 / (M_2PI * (1.0 - light.cosOpeningAngle)) : 0.0;
    }

    return 0.0;
}

float lightPdf(const PathVertex vertex, const PathVertex next)
{
    if (vertex.isInfinite())
    {
        if (uniforms.sceneRadius == 0.0)
            return 0.0;

        float pdf = 1.0 / (M_PI * uniforms.sceneRadius * uniforms.sceneRadius);
        if (next.isOnSurface())
            pdf *= abs(dot(next.normalW, vertex.wi));

        return pdf;
    }

    return convertDensity(vertex, lightDirectionPdf(vertex, directionTo(vertex, next)), next);
}

bool sampleIncidentLight(const PathVertex reference, inout SampleGenerator sg, out PathVertex sampled)
{
    sampled = selectLight(sg);
    const float choicePdf = 1.0 / float(lightCount());
    if (sampled.lightType == BdptLightType::Emissive)
    {
        TriangleLightSample ls;
        if (!sampleTriangle(reference.posW, sampled.lightIndex, sampleNext2D(sg), ls))
            return false;

        sampled.posW = ls.posW;
        sampled.normalW = ls.normalW;
        sampled.beta = ls.Le / (choicePdf * ls.pdf);
    }
    else if (sampled.lightType == BdptLightType::Environment)
    {
        EnvMapSampler sampler = {};
        EnvMapSample ls;
        sampler.sample(sampleNext2D(sg), ls);
        sampled.wi = ls.dir;
        sampled.beta = ls.Le / (choicePdf * ls.pdf);
    }
    else
    {
        AnalyticLightSample ls;
        if (!sampleLight(reference.posW, gScene.getLight(sampled.lightIndex), sg, ls))
            return false;

        sampled.posW = ls.posW;
        sampled.normalW = ls.normalW;
        sampled.wi = ls.dir;
        // AnalyticLightSample.Li is already divided by its conditional PDF.
        sampled.beta = ls.Li / choicePdf;
    }
    sampled.pdfFwd = lightOriginPdf(sampled);

    return any(sampled.beta > 0.0);
}

bool sampleEmittedLight(inout SampleGenerator sg, out PathVertex endpoint, out RayDesc ray,
    out float3 beta, out float directionPdf)
{
    endpoint = {};
    ray = {};
    beta = float3(0.0);
    directionPdf = 0.0;
    if (lightCount() == 0)
        return false;

    endpoint = selectLight(sg);
    const float choicePdf = 1.0 / float(lightCount());
    const float2 positionSample = sampleNext2D(sg);
    const float2 directionSample = sampleNext2D(sg);
    float positionPdf = 1.0;
    float cosine = 1.0;
    float3 emission;
    if (endpoint.lightType == BdptLightType::Emissive || endpoint.lightType == BdptLightType::Rect)
    {
        if (endpoint.lightType == BdptLightType::Emissive)
        {
            const EmissiveTriangle triangle = gScene.lightCollection.getTriangle(endpoint.lightIndex);
            if (triangle.area <= 0.0)
                return false;

            const float root = sqrt(positionSample.x);
            const float3 barycentrics = float3(1.0 - root, root * (1.0 - positionSample.y), root * positionSample.y);
            const float2 uv = triangle.getTexCoord(barycentrics);
            if (gScene.materials.alphaTest(uv, triangle.materialID))
                return false;

            endpoint.posW = triangle.getPosition(barycentrics);
            endpoint.normalW = triangle.normal;
            emission = gScene.materials.evalEmissive(triangle.materialID, uv);
            positionPdf = 1.0 / triangle.area;
        }
        else
        {
            const LightData light = gScene.getLight(endpoint.lightIndex);
            endpoint.posW = mul(light.transMat, float4(positionSample * 2.0 - 1.0, 0.0, 1.0)).xyz;
            endpoint.normalW = normalize(mul(light.transMatIT, float4(0.0, 0.0, 1.0, 0.0)).xyz);
            emission = light.intensity;
            positionPdf = 1.0 / light.surfaceArea;
        }
        const float radius = sqrt(directionSample.x);
        const float phi = M_2PI * directionSample.y;
        cosine = sqrt(1.0 - directionSample.x);
        ray.Direction = ShadingFrame(endpoint.normalW).fromLocal(float3(radius * cos(phi), radius * sin(phi), cosine));
        directionPdf = cosine * M_1_PI;
    }
    else if (endpoint.lightType == BdptLightType::Point)
    {
        const LightData light = gScene.getLight(endpoint.lightIndex);
        if (light.cosOpeningAngle == 1.0)
            return false;

        const float z = lerp(1.0, light.cosOpeningAngle, directionSample.x);
        const float radius = sqrt(max(0.0, 1.0 - z * z));
        const float phi = M_2PI * directionSample.y;
        ray.Direction = ShadingFrame(light.dirW).fromLocal(float3(radius * cos(phi), radius * sin(phi), z));
        endpoint.posW = light.posW;
        directionPdf = 1.0 / (M_2PI * (1.0 - light.cosOpeningAngle));

        const float cosTheta = dot(ray.Direction, light.dirW);
        float falloff = 1.0;
        if (cosTheta < light.cosOpeningAngle)
            falloff = 0.0;
        else if (light.penumbraAngle > 0.0)
        {
            const float deltaAngle = light.openingAngle - acos(clamp(cosTheta, -1.0, 1.0));
            falloff = smoothstep(0.0, light.penumbraAngle, deltaAngle);
        }
        emission = light.intensity * falloff;
    }
    else
    {
        if (uniforms.sceneRadius == 0.0)
            return false;

        if (endpoint.lightType == BdptLightType::Environment)
        {
            EnvMapSampler sampler = {};
            EnvMapSample ls;
            sampler.sample(directionSample, ls);
            ray.Direction = -ls.dir;
            directionPdf = ls.pdf;
            emission = ls.Le;
        }
        else
        {
            const LightData light = gScene.getLight(endpoint.lightIndex);
            ray.Direction = light.dirW;
            directionPdf = 1.0;
            emission = light.intensity;
        }
        const float radius = uniforms.sceneRadius * sqrt(positionSample.x);
        const float phi = M_2PI * positionSample.y;
        const float3 disk = ShadingFrame(ray.Direction).fromLocal(float3(radius * cos(phi), radius * sin(phi), 0.0));
        endpoint.posW = uniforms.sceneCenter - ray.Direction * uniforms.sceneRadius + disk;
        endpoint.wi = -ray.Direction;
        positionPdf = 1.0 / (M_PI * uniforms.sceneRadius * uniforms.sceneRadius);
    }
    if (directionPdf == 0.0 || !any(emission > 0.0))
        return false;

    endpoint.beta = emission;
    endpoint.pdfFwd = lightOriginPdf(endpoint);
    beta = emission * (cosine / (choicePdf * positionPdf * directionPdf));
    ray.Origin = offsetOrigin(endpoint, ray.Direction);
    ray.TMin = 0.0;
    ray.TMax = FLT_MAX;

    return true;
}

#endif
