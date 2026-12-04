#include "algorithms/shared/atomics.slang"
#include "bdpt_camera.slang"
#include "bdpt_lights.slang"

[format("rgba32f")] RWTexture2D<float4> cameraRadiance;
RWStructuredBuffer<uint> splats;

bool insideCameraClipRange(float3 position)
{
    const CameraData camera = gScene.camera.data;
    const float distance = dot(position - camera.posW, camera.cameraW);

    return distance >= camera.nearZ && distance <= camera.farZ;
}

// Reverse densities at the four vertices affected by replacing the connection edge.
// Each field names the destination of the density, in the same measure as PathVertex.pdfRev.
struct ConnectionPdfs
{
    float cameraEndpointReverse;    // Density at camera[t - 1], sampled from the light side.
    float cameraPredecessorReverse; // Density at camera[t - 2], sampled through camera[t - 1].
    float lightEndpointReverse;     // Density at light[s - 1], sampled from the camera side.
    float lightPredecessorReverse;  // Density at light[s - 2], sampled through light[s - 1].
};

uint randomWalk(__ref PathVertex path[kVertexCapacity], RayDesc ray, float3 beta, float pdfFwd,
    uint maxVertices, TransportMode mode, inout SampleGenerator sg)
{
    uint count = 1;
    for (uint index = 1; index < maxVertices; ++index)
    {
        const HitInfo hit = traceScatterRay(ray);
        PathVertex vertex = {};
        vertex.beta = beta;
        vertex.wi = -ray.Direction;
        vertex.hit = hit;
        if (!hit.isValid())
        {
#if HAS_ENV
            if (mode == TransportMode::Radiance)
            {
                vertex.type = VertexType::Light;
                vertex.lightType = BdptLightType::Environment;
                vertex.wi = ray.Direction;
                vertex.pdfFwd = pdfFwd;
                path[index] = vertex;
                ++count;
            }
#endif
            break;
        }

        const ShadingData sd = loadShadingData(hit, ray.Origin, ray.Direction);
        const StandardMaterialInstance mi = gScene.materials.getMaterialInstance(sd);
        vertex.type = VertexType::Surface;
        vertex.posW = sd.posW;
        vertex.normalW = sd.faceN;
        vertex.connectible = (mi.getLobeTypes(sd) & uint(LobeType::NonDelta)) != 0;
        const TriangleHit triangleHit = hit.getTriangleHit();
        const uint lightIndex = gScene.lightCollection.getTriangleIndex(triangleHit.instanceID, triangleHit.primitiveIndex);
        
        if (lightIndex != LightCollection::kInvalidIndex)
        {
            vertex.lightType = BdptLightType::Emissive;
            vertex.lightIndex = lightIndex;
        }
        
        vertex.pdfFwd = convertDensity(path[index - 1u], pdfFwd, vertex);
        if (index == 1 && path[0].isInfinite())
            vertex.pdfFwd = lightPdf(path[0], vertex);

        path[index] = vertex;
        ++count;
        if (count == maxVertices)
            break;

        BSDFSample sampled;
        if (!mi.sample(sd, sg, sampled))
            break;

        float3 weight;
        float pdfRev;
        if (sampled.isLobe(LobeType::Delta))
        {
            path[index].delta = true;
            pdfFwd = pdfRev = 0.0;
            weight = sampled.weight;
            if (mode == TransportMode::Importance)
                weight *= deltaImportanceCorrection(sd, mi, sampled);
        }
        else
        {
            pdfFwd = sampled.pdf;
            if (pdfFwd == 0.0)
                break;

            // StandardMaterial samples one lobe. BDPT uses the marginal mixture
            // density, so its throughput must evaluate the full continuous BSDF.
            const ShadingData reverseSd = shadingDataForView(sd, sampled.wo);
            const StandardMaterialInstance reverseMi = gScene.materials.getMaterialInstance(reverseSd);
            if (mode == TransportMode::Radiance)
                weight = mi.eval(sd, sampled.wo, sg);
            else
                weight = evalImportanceScattering(reverseSd, reverseMi, sd.V, sg);
            weight /= pdfFwd;
            pdfRev = reverseMi.evalPdf(reverseSd, sd.V);
        }
        if (!any(weight > 0.0))
            break;

        beta *= weight;
        path[index - 1u].pdfRev = convertDensity(vertex, pdfRev, path[index - 1u]);
        ray.Origin = offsetOrigin(vertex, sampled.wo);
        ray.Direction = sampled.wo;
        ray.TMin = 0.0;
        ray.TMax = FLT_MAX;
    }

    return count;
}

float logDensityRatio(float numerator, float denominator)
{
    // Delta densities are represented by zero; adjacent delta strategies are
    // excluded below. Remapping these masses keeps ratios across specular chains.
    return log(numerator == 0.0 ? 1.0 : numerator) - log(denominator == 0.0 ? 1.0 : denominator);
}

void addMisRatio(inout float logSum, float logRatio)
{
    // Power heuristic in log space avoids overflow along long/specular paths.
    const float term = 2.0 * logRatio;
    const float largest = max(logSum, term);
    logSum = largest + log(exp(logSum - largest) + exp(term - largest));
}

float misWeight(__constref PathVertex light[kVertexCapacity], __constref PathVertex camera[kVertexCapacity],
    PathVertex lightEndpoint, uint s, uint t, const ConnectionPdfs pdfs)
{
    if (s + t == 2)
        return 1.0;

    float logSum = 0.0;
    float logRatio = 0.0;
    for (int index = int(t) - 1; index > 0; --index)
    {
        const PathVertex vertex = camera[index];
        const float reversePdf = index == int(t) - 1 ? pdfs.cameraEndpointReverse
            : (index == int(t) - 2 ? pdfs.cameraPredecessorReverse : vertex.pdfRev);
        logRatio += logDensityRatio(reversePdf, vertex.pdfFwd);
        const bool delta = index == int(t) - 1 ? false : vertex.delta;
        if (!delta && !camera[index - 1].delta && (index != 1 || uniforms.lightTracing != 0))
            addMisRatio(logSum, logRatio);
    }

    logRatio = 0.0;
    for (int index = int(s) - 1; index >= 0; --index)
    {
        const PathVertex vertex = index == int(s) - 1 ? lightEndpoint : light[index];
        const float reversePdf = index == int(s) - 1 ? pdfs.lightEndpointReverse
            : (index == int(s) - 2 ? pdfs.lightPredecessorReverse : vertex.pdfRev);
        logRatio += logDensityRatio(reversePdf, vertex.pdfFwd);
        const bool delta = index == int(s) - 1 ? false : vertex.delta;
        const bool previousDelta = index > 0 ? light[index - 1].delta : !vertex.isHittableLight();
        if (!delta && !previousDelta)
            addMisRatio(logSum, logRatio);
    }

    return exp(-logSum);
}

// s = 0: the camera subpath itself reaches an emitter.
float3 evaluateCameraEmission(__constref PathVertex light[kVertexCapacity],
    __constref PathVertex camera[kVertexCapacity], uint t, float3 emission)
{
    const PathVertex endpoint = camera[t - 1u];
    const float3 contribution = endpoint.beta * emission;
    if (!any(contribution > 0.0))
        return float3(0.0);

    ConnectionPdfs pdfs = {};
    pdfs.cameraEndpointReverse = lightOriginPdf(endpoint);
    pdfs.cameraPredecessorReverse = lightPdf(endpoint, camera[t - 2u]);

    return contribution * misWeight(light, camera, endpoint, 0u, t, pdfs);
}

// t = 1, s >= 2: project a light-subpath surface vertex onto the camera.
float3 connectToCamera(__constref PathVertex light[kVertexCapacity],
    __constref PathVertex camera[kVertexCapacity], uint s, inout SampleGenerator sg, out float2 raster)
{
    raster = float2(0.0);
    const PathVertex lightEndpoint = light[s - 1u];
    const PathVertex cameraEndpoint = camera[0];
    if (!lightEndpoint.connectible)
        return float3(0.0);

    const float3 offset = lightEndpoint.posW - cameraEndpoint.posW;
    const float distanceSquared = dot(offset, offset);
    if (distanceSquared == 0.0 || !insideCameraClipRange(lightEndpoint.posW))
        return float3(0.0);

    const float3 direction = offset * rsqrt(distanceSquared);
    if (!projectCamera(direction, raster))
        return float3(0.0);

    const ShadingData lightReverseSd = vertexShadingData(lightEndpoint, -direction);
    const StandardMaterialInstance lightReverseMaterial = gScene.materials.getMaterialInstance(lightReverseSd);
    const float cameraResponse = cameraPdf(direction) / distanceSquared;
    const float3 contribution = lightEndpoint.beta
        * evalImportanceScattering(lightReverseSd, lightReverseMaterial, lightEndpoint.wi, sg) * cameraResponse;
    if (!any(contribution > 0.0) || !visible(lightEndpoint, cameraEndpoint))
        return float3(0.0);

    const PathVertex lightPrevious = light[s - 2u];
    const float3 lightPreviousDirection = directionTo(lightEndpoint, lightPrevious);
    ConnectionPdfs pdfs = {};
    pdfs.cameraEndpointReverse = convertDensity(lightEndpoint,
        scatteringPdf(lightReverseSd, lightPreviousDirection, directionTo(lightEndpoint, cameraEndpoint)), cameraEndpoint);
    pdfs.lightEndpointReverse = convertDensity(cameraEndpoint, cameraPdf(directionTo(cameraEndpoint, lightEndpoint)), lightEndpoint);
    pdfs.lightPredecessorReverse = convertDensity(lightEndpoint,
        lightReverseMaterial.evalPdf(lightReverseSd, lightPreviousDirection), lightPrevious);

    return contribution * misWeight(light, camera, lightEndpoint, s, 1u, pdfs);
}

// s = 1, t >= 2: independently sample an incident light at a camera-subpath surface.
float3 connectIncidentLight(__constref PathVertex light[kVertexCapacity],
    __constref PathVertex camera[kVertexCapacity], uint t, const ShadingData cameraSd,
    const StandardMaterialInstance cameraMaterial, inout SampleGenerator sg)
{
    const PathVertex cameraEndpoint = camera[t - 1u];
    PathVertex lightEndpoint;
    if (!sampleIncidentLight(cameraEndpoint, sg, lightEndpoint))
        return float3(0.0);
    if (!cameraEndpoint.connectible)
        return float3(0.0);

    const float3 direction = directionTo(cameraEndpoint, lightEndpoint);
    const float3 contribution = cameraEndpoint.beta * cameraMaterial.eval(cameraSd, direction, sg) * lightEndpoint.beta;
    if (!any(contribution > 0.0) || !visible(cameraEndpoint, lightEndpoint))
        return float3(0.0);

    const PathVertex cameraPrevious = camera[t - 2u];
    const float3 cameraPreviousDirection = directionTo(cameraEndpoint, cameraPrevious);
    ConnectionPdfs pdfs = {};
    pdfs.cameraEndpointReverse = lightPdf(lightEndpoint, cameraEndpoint);
    pdfs.cameraPredecessorReverse = convertDensity(cameraEndpoint,
        scatteringPdf(cameraSd, direction, cameraPreviousDirection), cameraPrevious);
    pdfs.lightEndpointReverse = convertDensity(cameraEndpoint,
        scatteringPdf(cameraSd, cameraPreviousDirection, direction), lightEndpoint);

    return contribution * misWeight(light, camera, lightEndpoint, 1u, t, pdfs);
}

// s >= 2, t >= 2: connect two surface vertices.
float3 connectSurfaceVertices(__constref PathVertex light[kVertexCapacity],
    __constref PathVertex camera[kVertexCapacity], uint s, uint t, const ShadingData cameraSd,
    const StandardMaterialInstance cameraMaterial, inout SampleGenerator sg)
{
    const PathVertex cameraEndpoint = camera[t - 1u];
    const PathVertex lightEndpoint = light[s - 1u];
    if (!cameraEndpoint.connectible || !lightEndpoint.connectible)
        return float3(0.0);

    const float3 offset = lightEndpoint.posW - cameraEndpoint.posW;
    const float distanceSquared = dot(offset, offset);
    if (distanceSquared == 0.0)
        return float3(0.0);

    const float3 direction = offset * rsqrt(distanceSquared);
    const ShadingData lightReverseSd = vertexShadingData(lightEndpoint, -direction);
    const StandardMaterialInstance lightReverseMaterial = gScene.materials.getMaterialInstance(lightReverseSd);
    const float3 contribution = cameraEndpoint.beta * cameraMaterial.eval(cameraSd, direction, sg)
        * evalImportanceScattering(lightReverseSd, lightReverseMaterial, lightEndpoint.wi, sg)
        * lightEndpoint.beta / distanceSquared;
    if (!any(contribution > 0.0) || !visible(cameraEndpoint, lightEndpoint))
        return float3(0.0);

    const PathVertex cameraPrevious = camera[t - 2u];
    const PathVertex lightPrevious = light[s - 2u];
    const float3 cameraPreviousDirection = directionTo(cameraEndpoint, cameraPrevious);
    const float3 lightPreviousDirection = directionTo(lightEndpoint, lightPrevious);
    const float3 cameraToLight = directionTo(cameraEndpoint, lightEndpoint);
    ConnectionPdfs pdfs = {};
    pdfs.cameraEndpointReverse = convertDensity(lightEndpoint,
        scatteringPdf(lightReverseSd, lightPreviousDirection, directionTo(lightEndpoint, cameraEndpoint)), cameraEndpoint);
    pdfs.cameraPredecessorReverse = convertDensity(cameraEndpoint,
        scatteringPdf(cameraSd, cameraToLight, cameraPreviousDirection), cameraPrevious);
    pdfs.lightEndpointReverse = convertDensity(cameraEndpoint,
        scatteringPdf(cameraSd, cameraPreviousDirection, cameraToLight), lightEndpoint);
    pdfs.lightPredecessorReverse = convertDensity(lightEndpoint,
        lightReverseMaterial.evalPdf(lightReverseSd, lightPreviousDirection), lightPrevious);

    return contribution * misWeight(light, camera, lightEndpoint, s, t, pdfs);
}

void splat(float2 raster, float3 value)
{
    const uint2 pixel = uint2(raster);
    const uint  index = 3u * (pixel.x + pixel.y * uniforms.frameDim.x);
    for (uint channel = 0; channel < 3; ++channel)
        atomicAddFloat(splats, index + channel, value[channel]);
}

[numthreads(8, 8, 1)]
void computeMain(uint3 threadID : SV_DispatchThreadID)
{
    const uint2 pixel = threadID.xy;
    if (any(pixel >= uniforms.frameDim))
        return;

    SampleGenerator sg = createPathSampleGenerator(pixel, uniforms.frameDim.x, uniforms.sampleIndex);
    
    PathVertex camera[kVertexCapacity];
    PathVertex light[kVertexCapacity];
    light[0] = {};
    camera[0] = cameraVertex();
    const RayDesc cameraRay = sampleCameraRay(pixel, sg);
    const uint cameraCount = randomWalk(camera, cameraRay, float3(1.0), cameraPdf(cameraRay.Direction),
        uniforms.maxPathLength + 1u, TransportMode::Radiance, sg);

    uint lightVertexCount = 0;
    RayDesc lightRay;
    float3 beta;
    float directionPdf;
    PathVertex endpoint;
    
    if (sampleEmittedLight(sg, endpoint, lightRay, beta, directionPdf))
    {
        light[0] = endpoint;
        lightVertexCount = randomWalk(light, lightRay, beta, directionPdf,
            uniforms.maxPathLength, TransportMode::Importance, sg);
    }

    // NEE remains available even if the independently emitted light path misses.
    const uint maxS = max(lightVertexCount, lightCount() > 0 ? 1u : 0u);
    float3 radiance = float3(0.0);
    
    for (uint t = 1; t <= cameraCount; ++t)
    {
        const uint maxLightVertices = min(maxS, uniforms.maxPathLength + 1u - t);
        if (t == 1)
        {
            if (uniforms.lightTracing != 0)
            {
                for (uint s = 2; s <= maxLightVertices; ++s)
                {
                    float2 raster;
                    const float3 contribution = connectToCamera(light, camera, s, sg, raster);
                    if (any(contribution > 0.0))
                        splat(raster, contribution);
                }
            }

            continue;
        }

        const PathVertex endpoint = camera[t - 1u];
        if (endpoint.isInfinite())
        {
            radiance += evaluateCameraEmission(light, camera, t, gScene.envMap.eval(endpoint.wi));

            continue;
        }
        if (maxLightVertices == 0 && !endpoint.isLight())
            continue;

        // This scope contains only surface vertices. All cached shading state is valid
        // before it is shared by emission, direct lighting, and surface connections.
        const ShadingData sd = vertexShadingData(endpoint, endpoint.wi);
        const StandardMaterialInstance material = gScene.materials.getMaterialInstance(sd);
        if (endpoint.isLight())
            radiance += evaluateCameraEmission(light, camera, t, material.getProperties(sd).emission);
        if (maxLightVertices > 0)
            radiance += connectIncidentLight(light, camera, t, sd, material, sg);
        for (uint s = 2; s <= maxLightVertices; ++s)
            radiance += connectSurfaceVertices(light, camera, s, t, sd, material, sg);
    }
    cameraRadiance[pixel] = float4(radiance, 1.0);
}
