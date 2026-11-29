#include "passes/shared/path_tracing.slang"
#include "Rendering/Lights/LightHelpers.slang"
#include "Rendering/Lights/EmissiveLightSamplerHelpers.slang"
#include "Rendering/Lights/EnvMapSampler.slang"
#include "Utils/Color/ColorHelpers.slang"

enum class RestirLightType : uint
{
    None,
    Analytic,
    Emissive,
};

// A fixed sample domain: discrete light index and uniform [0,1)^2 light coordinates.
struct RestirLightSample
{
    RestirLightType type;
    uint lightIndex;
    float2 uv;
};

struct Reservoir
{
    RestirLightSample lightSample;
    float targetPdf;
    float weight;       // Finalized inverse-PDF weight, not the streaming weight sum.
    uint sampleCount;
};

struct SurfaceData
{
    PackedHitInfo hit;
    float3 viewDirection; // Retains the source frame's view for BSDF reevaluation.
    float viewDepth;      // Camera distance; negative for background pixels.
    float3 normalW;       // Shading normal used for surface matching.
};

struct ReservoirRecord
{
    Reservoir reservoir;
    SurfaceData surface;
};

struct PathTracingUniforms
{
    uint sampleSeed;
    uint spatialReuse;
};

static const uint kCandidateCount = 5;
static const float kNormalThreshold = 0.5f;
static const float kDepthThreshold = 0.1f;
static const uint kMaxHistoryLength = 20;
static const uint kTemporalSearchCount = 9;
static const float kTemporalSearchDiameter = 4.f;
static const uint kSpatialNeighborCount = 1;
static const float kSpatialRadius = 30.f;
static const uint kSampleStreamsPerFrame = 2;

ConstantBuffer<PathTracingUniforms> uniforms;
StructuredBuffer<ReservoirRecord> sourceReservoirs;
RWStructuredBuffer<ReservoirRecord> outputReservoirs;
Texture2D<PackedHitInfo> vbuffer;
Texture2D<float2> mvec;
[format("rgba32f")] RWTexture2D<float4> outputImage;

bool surfacesMatch(const SurfaceData current, const SurfaceData neighbor)
{
    return neighbor.viewDepth >= 0.f
        && dot(current.normalW, neighbor.normalW) >= kNormalThreshold
        && abs(current.viewDepth - neighbor.viewDepth) <= kDepthThreshold * max(current.viewDepth, neighbor.viewDepth);
}

ShadingData loadSurfaceShadingData(const SurfaceData surface)
{
    return loadShadingData(HitInfo(surface.hit), float3(0.f), -surface.viewDirection);
}

float3 evaluateLightSample(
    const ShadingData sd, const StandardMaterialInstance mi, const RestirLightSample lightSample,
    inout SampleGenerator state)
{
    float3 direction;
    float lightDistance;
    float3 incident;
    if (lightSample.type == RestirLightType::Analytic)
    {
        const LightData light = gScene.getLight(lightSample.lightIndex);
        AnalyticLightSample sample = {};
        bool valid = false;
        switch (LightType(light.type))
        {
        case LightType::Point: valid = samplePointLight(sd.posW, light, sample); break;
        case LightType::Directional: valid = sampleDirectionalLight(sd.posW, light, sample); break;
        case LightType::Rect: valid = sampleRectAreaLight(sd.posW, light, lightSample.uv, sample); break;
        }
        if (!valid)
            return float3(0.f);

        direction = sample.dir;
        lightDistance = sample.distance;
        // Rect Li already contains area * cos(light) / distance^2, the Jacobian to our UV domain.
        incident = sample.Li;
    }
    else if (lightSample.type == RestirLightType::Emissive)
    {
        TriangleLightSample sample = {};
        if (!sampleTriangle(sd.posW, lightSample.lightIndex, lightSample.uv, sample))
            return float3(0.f);

        direction = sample.dir;
        lightDistance = sample.distance;
        // Convert from solid angle to the same uniform light-UV measure at every surface.
        incident = sample.Le / sample.pdf;
    }
    else
    {
        return float3(0.f);
    }

    const float3 contribution = mi.eval(sd, direction, state) * incident;
    const float3 shadowOrigin = computeRayOrigin(sd.posW, dot(sd.faceN, direction) >= 0.f ? sd.faceN : -sd.faceN);
    if (!any(contribution > 0.f) || !traceShadowRay(shadowOrigin, direction, lightDistance))
        return float3(0.f);

    return contribution;
}

float evaluateTarget(const SurfaceData surface, const RestirLightSample lightSample, inout SampleGenerator state)
{
    const ShadingData sd = loadSurfaceShadingData(surface);
    const StandardMaterialInstance mi = gScene.materials.getMaterialInstance(sd);

    return luminance(evaluateLightSample(sd, mi, lightSample, state));
}

bool streamSample(
    inout Reservoir reservoir, inout float weightSum, const RestirLightSample lightSample,
    float targetPdf, float candidateWeight, uint sampleCount, inout SampleGenerator state)
{
    reservoir.sampleCount += sampleCount;
    weightSum += candidateWeight;
    const bool selected = sampleNext1D(state) * weightSum < candidateWeight;
    if (selected)
    {
        reservoir.lightSample = lightSample;
        reservoir.targetPdf = targetPdf;
    }

    return selected;
}

bool combineReservoir(
    inout Reservoir result, inout float weightSum, const Reservoir candidate,
    float targetAtCurrent, inout SampleGenerator state)
{
    const float candidateWeight = targetAtCurrent * candidate.weight * float(candidate.sampleCount);

    return streamSample(result, weightSum, candidate.lightSample, targetAtCurrent, candidateWeight, candidate.sampleCount, state);
}

void finalizeReservoir(inout Reservoir reservoir, float weightSum, float selectedSourceTarget, float normalizationSum)
{
    reservoir.weight = reservoir.targetPdf > 0.f && normalizationSum > 0.f
        ? (weightSum / reservoir.targetPdf) * (selectedSourceTarget / normalizationSum) : 0.f;
}

Reservoir generateCandidates(const ShadingData sd, const StandardMaterialInstance mi, inout SampleGenerator state)
{
    Reservoir reservoir = {};
    const uint analyticCount = USE_ANALYTIC_LIGHTS != 0 ? gScene.getLightCount() : 0;
    const uint triangleCount = USE_EMISSIVE_LIGHTS != 0 ? gScene.lightCollection.getTriangleCount() : 0;
    const uint analyticGroups = uint(analyticCount > 0);
    const uint groupCount = analyticGroups + uint(triangleCount > 0);
    if (groupCount == 0)
        return reservoir;

    float weightSum = 0.f;
    for (uint i = 0; i < kCandidateCount; ++i)
    {
        const uint group = min(uint(sampleNext1D(state) * groupCount), groupCount - 1u);
        const bool analytic = group < analyticGroups;
        const uint lightCount = analytic ? analyticCount : triangleCount;
        RestirLightSample lightSample;
        lightSample.type = analytic ? RestirLightType::Analytic : RestirLightType::Emissive;
        lightSample.lightIndex = min(uint(sampleNext1D(state) * lightCount), lightCount - 1u);
        lightSample.uv = sampleNext2D(state);
        const float sourcePdf = 1.f / (float(groupCount) * float(lightCount));
        const float targetPdf = luminance(evaluateLightSample(sd, mi, lightSample, state));
        streamSample(reservoir, weightSum, lightSample, targetPdf, targetPdf / sourcePdf, 1, state);
    }
    finalizeReservoir(reservoir, weightSum, 1.f, float(reservoir.sampleCount));

    return reservoir;
}

bool findTemporalNeighbor(
    uint2 pixel, uint2 frameDim, const SurfaceData surface, inout SampleGenerator state, out ReservoirRecord neighbor)
{
    neighbor = {};
    if (uniforms.sampleSeed == 0)
        return false;

    const float2 motion = mvec.Load(int3(pixel, 0)) * float2(frameDim);
    if (!all(isfinite(motion)))
        return false;

    const int2 previousPixel = int2(round(float2(pixel) + motion + sampleNext2D(state) - 0.5f));
    for (uint i = 0; i < kTemporalSearchCount; ++i)
    {
        const int2 offset = i == 0 ? int2(0) : int2((sampleNext2D(state) - 0.5f) * kTemporalSearchDiameter);
        const int2 candidatePixel = previousPixel + offset;
        if (any(candidatePixel < 0) || any(candidatePixel >= int2(frameDim)))
            continue;

        const ReservoirRecord candidate = sourceReservoirs[uint(candidatePixel.x) + uint(candidatePixel.y) * frameDim.x];
        if (!surfacesMatch(surface, candidate.surface))
            continue;

        neighbor = candidate;

        return true;
    }

    return false;
}

Reservoir resampleTemporal(
    uint2 pixel, uint2 frameDim, const SurfaceData surface, const ShadingData sd,
    const StandardMaterialInstance mi, Reservoir initial, inout SampleGenerator state)
{
    ReservoirRecord neighbor;
    if (!findTemporalNeighbor(pixel, frameDim, surface, state, neighbor))
        return initial;

    // A finalized weight is invariant under the history-count cap.
    neighbor.reservoir.sampleCount = min(neighbor.reservoir.sampleCount, kMaxHistoryLength * initial.sampleCount);
    Reservoir result = {};
    float weightSum = 0.f;
    combineReservoir(result, weightSum, initial, initial.targetPdf, state);
    const float neighborTarget = luminance(evaluateLightSample(sd, mi, neighbor.reservoir.lightSample, state));
    const bool selectedNeighbor = combineReservoir(result, weightSum, neighbor.reservoir, neighborTarget, state);

    // Falcor/RTXDI's MIS-like normalization, evaluated with visibility at both source surfaces.
    const float targetAtNeighbor = evaluateTarget(neighbor.surface, result.lightSample, state);
    const float normalizationSum = result.targetPdf * float(initial.sampleCount)
        + targetAtNeighbor * float(neighbor.reservoir.sampleCount);
    finalizeReservoir(result, weightSum, selectedNeighbor ? targetAtNeighbor : result.targetPdf, normalizationSum);

    return result;
}

Reservoir resampleSpatial(
    uint2 pixel, uint2 frameDim, const SurfaceData surface, const ShadingData sd,
    const StandardMaterialInstance mi, inout SampleGenerator state)
{
    const uint pixelIndex = pixel.x + pixel.y * frameDim.x;
    const Reservoir center = sourceReservoirs[pixelIndex].reservoir;
    Reservoir result = {};
    float weightSum = 0.f;
    combineReservoir(result, weightSum, center, center.targetPdf, state);
    uint neighborIndices[kSpatialNeighborCount];
    uint neighborCount = 0;
    int selectedNeighbor = -1;
    for (uint i = 0; i < kSpatialNeighborCount; ++i)
    {
        const float2 u = sampleNext2D(state);
        const float radius = kSpatialRadius * sqrt(u.x);
        const float angle = M_2PI * u.y;
        const int2 neighborPixel = int2(pixel) + int2(radius * float2(cos(angle), sin(angle)));
        if (any(neighborPixel < 0) || any(neighborPixel >= int2(frameDim)) || all(neighborPixel == int2(pixel)))
            continue;

        const uint neighborIndex = uint(neighborPixel.x) + uint(neighborPixel.y) * frameDim.x;
        const ReservoirRecord neighbor = sourceReservoirs[neighborIndex];
        if (!surfacesMatch(surface, neighbor.surface))
            continue;

        neighborIndices[neighborCount] = neighborIndex;
        const float targetAtCurrent = luminance(evaluateLightSample(sd, mi, neighbor.reservoir.lightSample, state));
        if (combineReservoir(result, weightSum, neighbor.reservoir, targetAtCurrent, state))
            selectedNeighbor = int(neighborCount);
        ++neighborCount;
    }

    float selectedSourceTarget = result.targetPdf;
    float normalizationSum = result.targetPdf * float(center.sampleCount);
    for (uint i = 0; i < neighborCount; ++i)
    {
        const ReservoirRecord neighbor = sourceReservoirs[neighborIndices[i]];
        const float targetAtNeighbor = evaluateTarget(neighbor.surface, result.lightSample, state);
        normalizationSum += targetAtNeighbor * float(neighbor.reservoir.sampleCount);
        if (selectedNeighbor == int(i))
            selectedSourceTarget = targetAtNeighbor;
    }
    finalizeReservoir(result, weightSum, selectedSourceTarget, normalizationSum);

    return result;
}

[shader("anyhit")]
void scatterAnyHitMain(inout ScatterRayPayload payload, BuiltInTriangleIntersectionAttributes attributes)
{
    if (alphaTest(getGeometryInstanceID(), PrimitiveIndex(), attributes))
        IgnoreHit();
}

[shader("anyhit")]
void visibilityAnyHitMain(inout ShadowRayData payload, BuiltInTriangleIntersectionAttributes attributes)
{
    if (alphaTest(getGeometryInstanceID(), PrimitiveIndex(), attributes))
        IgnoreHit();
}

[shader("raygeneration")]
void raygenMain()
{
    const uint2 pixel = DispatchRaysIndex().xy;
    const uint2 frameDim = DispatchRaysDimensions().xy;
    const uint pixelIndex = pixel.x + pixel.y * frameDim.x;
    const uint seed = uniforms.sampleSeed * kSampleStreamsPerFrame + uniforms.spatialReuse;
    SampleGenerator state = createPathSampleGenerator(pixel, frameDim.x, seed);
    const RayDesc ray = gScene.camera.computeRayPinhole(pixel, frameDim);
    const HitInfo hit = HitInfo(vbuffer.Load(int3(pixel, 0)));
    ReservoirRecord record = {};
    record.surface.viewDepth = -1.f;
    if (!hit.isValid())
    {
        outputReservoirs[pixelIndex] = record;
        if (uniforms.spatialReuse != 0)
        {
            EnvMapSampler envMapSampler = {};
            outputImage[pixel] = float4(envMapSampler.eval(ray.Direction), 1.f);
        }

        return;
    }

    const ShadingData sd = loadShadingData(hit, ray.Origin, ray.Direction);
    const StandardMaterialInstance mi = gScene.materials.getMaterialInstance(sd);
    const BSDFProperties props = mi.getProperties(sd);
    record.surface.hit = hit.pack();
    record.surface.viewDirection = sd.V;
    record.surface.viewDepth = distance(gScene.camera.getPosition(), sd.posW);
    record.surface.normalW = props.guideNormal;
    if (uniforms.spatialReuse == 0)
    {
        const Reservoir initial = generateCandidates(sd, mi, state);
        record.reservoir = resampleTemporal(pixel, frameDim, record.surface, sd, mi, initial, state);
    }
    else
    {
        record.reservoir = resampleSpatial(pixel, frameDim, record.surface, sd, mi, state);
        const float3 direct = evaluateLightSample(sd, mi, record.reservoir.lightSample, state) * record.reservoir.weight;
        outputImage[pixel] = float4(props.emission + direct, 1.f);
    }
    outputReservoirs[pixelIndex] = record;
}
