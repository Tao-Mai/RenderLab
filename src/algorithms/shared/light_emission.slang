#ifndef RENDERLAB_LIGHT_EMISSION_SLANG
#define RENDERLAB_LIGHT_EMISSION_SLANG

#include "Rendering/Lights/EnvMapSampler.slang"
#include "Rendering/Lights/LightHelpers.slang"
#include "Utils/Geometry/GeometryHelpers.slang"
#include "Utils/Math/ShadingFrame.slang"
#include "Utils/Sampling/SampleGenerator.slang"

// Sample a light, an emission position, and an emission direction. Power includes
// all three sampling PDFs; the caller divides by the number of emitted paths.
bool sampleLightEmission(
    float3 sceneCenter, float sceneRadius, inout SampleGenerator sg, out RayDesc ray, out float3 power
)
{
    ray                      = {};
    power                    = float3(0.0);
    const uint analyticCount = USE_ANALYTIC_LIGHTS != 0 ? gScene.getLightCount() : 0u;
    const uint triangleCount = USE_EMISSIVE_LIGHTS != 0 ? gScene.lightCollection.getTriangleCount() : 0u;
    const uint count         = analyticCount + triangleCount + uint(HAS_ENV);
    if (count == 0)
        return false;

    const uint   index           = min(uint(sampleNext1D(sg) * count), count - 1u);
    const float2 positionSample  = sampleNext2D(sg);
    const float2 directionSample = sampleNext2D(sg);
    LightData    light           = {};
    if (index < analyticCount)
        light = gScene.getLight(index);

    float3     position;
    float3     normal = float3(0.0);
    float3     emission;
    float      positionPdf = 1.0;
    float      directionPdf;
    float      cosine        = 1.0;
    const bool triangleLight = index >= analyticCount && index < analyticCount + triangleCount;
    const bool areaLight     = triangleLight || (index < analyticCount && LightType(light.type) == LightType::Rect);
    if (areaLight)
    {
        if (triangleLight)
        {
            const EmissiveTriangle triangle = gScene.lightCollection.getTriangle(index - analyticCount);
            if (triangle.area <= 0.0)
                return false;

            const float  root         = sqrt(positionSample.x);
            const float3 barycentrics = float3(1.0 - root, root * (1.0 - positionSample.y), root * positionSample.y);
            const float2 uv           = triangle.getTexCoord(barycentrics);
            if (gScene.materials.alphaTest(uv, triangle.materialID))
                return false;

            position    = triangle.getPosition(barycentrics);
            normal      = triangle.normal;
            emission    = gScene.materials.evalEmissive(triangle.materialID, uv);
            positionPdf = 1.0 / triangle.area;
        }
        else
        {
            position    = mul(light.transMat, float4(positionSample * 2.0 - 1.0, 0.0, 1.0)).xyz;
            normal      = normalize(mul(light.transMatIT, float4(0.0, 0.0, 1.0, 0.0)).xyz);
            emission    = light.intensity;
            positionPdf = 1.0 / light.surfaceArea;
        }
        const float radius = sqrt(directionSample.x);
        const float phi    = M_2PI * directionSample.y;
        cosine             = sqrt(1.0 - directionSample.x);
        ray.Direction      = ShadingFrame(normal).fromLocal(float3(radius * cos(phi), radius * sin(phi), cosine));
        directionPdf       = cosine * M_1_PI;
    }
    else if (index < analyticCount && LightType(light.type) == LightType::Point)
    {
        if (light.cosOpeningAngle == 1.0)
            return false;

        const float z      = lerp(1.0, light.cosOpeningAngle, directionSample.x);
        const float radius = sqrt(max(0.0, 1.0 - z * z));
        const float phi    = M_2PI * directionSample.y;
        ray.Direction      = ShadingFrame(light.dirW).fromLocal(float3(radius * cos(phi), radius * sin(phi), z));
        position           = light.posW;
        directionPdf       = 1.0 / (M_2PI * (1.0 - light.cosOpeningAngle));
        float falloff      = 1.0;
        if (light.penumbraAngle > 0.0)
        {
            const float deltaAngle = light.openingAngle - acos(clamp(dot(ray.Direction, light.dirW), -1.0, 1.0));
            falloff                = smoothstep(0.0, light.penumbraAngle, deltaAngle);
        }
        emission = light.intensity * falloff;
    }
    else
    {
        if (sceneRadius == 0.0)
            return false;

        if (index == analyticCount + triangleCount)
        {
            EnvMapSampler sampler = {};
            EnvMapSample  sampled;
            sampler.sample(directionSample, sampled);
            ray.Direction = -sampled.dir;
            directionPdf  = sampled.pdf;
            emission      = sampled.Le;
        }
        else
        {
            ray.Direction = light.dirW;
            directionPdf  = 1.0;
            emission      = light.intensity;
        }
        const float  radius = sceneRadius * sqrt(positionSample.x);
        const float  phi    = M_2PI * positionSample.y;
        const float3 disk   = ShadingFrame(ray.Direction).fromLocal(float3(radius * cos(phi), radius * sin(phi), 0.0));
        position            = sceneCenter - ray.Direction * sceneRadius + disk;
        positionPdf         = 1.0 / (M_PI * sceneRadius * sceneRadius);
    }
    if (directionPdf == 0.0 || !any(emission > 0.0))
        return false;

    power      = emission * (float(count) * cosine / (positionPdf * directionPdf));
    ray.Origin = areaLight ? computeRayOrigin(position, normal) : position;
    ray.TMin   = 0.0;
    ray.TMax   = FLT_MAX;

    return true;
}

#endif
