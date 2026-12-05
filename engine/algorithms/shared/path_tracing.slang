#ifndef RENDERLAB_PATH_TRACING_SLANG
#define RENDERLAB_PATH_TRACING_SLANG

#ifndef USE_INLINE_RAY_QUERIES
#define USE_INLINE_RAY_QUERIES 0
#endif

#include "Rendering/Lights/EnvMapSampler.slang"
#include "Scene/Raytracing.slang"
#include "Scene/Shading.slang"
#include "Utils/Math/MathConstants.slangh"
#include "Utils/Sampling/SampleGenerator.slang"

static const uint  kRussianRouletteStartBounce = 3;
static const float kShadowRayEpsilon           = 0.001f;

struct ShadowRayData
{
    uint visible;
};

struct ScatterRayPayload
{
    PackedHitInfo packedHit;
};

ShadingData loadShadingData(const HitInfo hit, const float3 rayOrigin, const float3 rayDir)
{
    VertexData v          = {};
    uint       materialID = {};

    if (hit.getType() == HitType::Triangle)
    {
        const TriangleHit triangleHit = hit.getTriangleHit();
        v          = gScene.getVertexData(triangleHit);
        materialID = gScene.getMaterialID(triangleHit.instanceID);
    }

    return gScene.materials.prepareShadingData(v, materialID, -rayDir);
}

RayDesc makeScatterRay(const ShadingData sd, const BSDFSample sample)
{
    RayDesc ray;
    ray.Origin    = sd.computeRayOrigin(!sample.isLobe(LobeType::Transmission));
    ray.Direction = sample.wo;
    ray.TMin      = 0.0;
    ray.TMax      = FLT_MAX;

    return ray;
}

float3 evalHitEmission(const HitInfo hit, const RayDesc ray)
{
    if (!hit.isValid())
        return EnvMapSampler().eval(ray.Direction);

    const ShadingData sd = loadShadingData(hit, ray.Origin, ray.Direction);

    return gScene.materials.getMaterialInstance(sd).getProperties(sd).emission;
}

bool traceShadowRay(const float3 origin, const float3 dir, const float distance)
{
    if (distance <= kShadowRayEpsilon)
        return true;

    RayDesc ray;
    ray.Origin    = origin;
    ray.Direction = dir;
    ray.TMin      = 0.f;
    ray.TMax      = distance < FLT_MAX ? distance - kShadowRayEpsilon : FLT_MAX;

#if USE_INLINE_RAY_QUERIES
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(gScene.rtAccel, RAY_FLAG_NONE, kSceneMask, ray);
    while (query.Proceed())
    {
        BuiltInTriangleIntersectionAttributes attributes;
        attributes.barycentrics = query.CandidateTriangleBarycentrics();
        if (!alphaTest(GeometryInstanceID(query.CandidateInstanceID()), query.CandidatePrimitiveIndex(), attributes))
            query.CommitNonOpaqueTriangleHit();
    }

    return query.CommittedStatus() == COMMITTED_NOTHING;
#else
    static const uint kRayFlags =
        RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER;
    ShadowRayData payload = { 0 };
    traceSceneRay(ray, RayType::Visibility, kRayFlags, payload);

    return payload.visible != 0;
#endif
}

HitInfo traceScatterRay(const RayDesc ray)
{
#if USE_INLINE_RAY_QUERIES
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(gScene.rtAccel, RAY_FLAG_NONE, kSceneMask, ray);
    while (query.Proceed())
    {
        BuiltInTriangleIntersectionAttributes attributes;
        attributes.barycentrics = query.CandidateTriangleBarycentrics();
        if (!alphaTest(GeometryInstanceID(query.CandidateInstanceID()), query.CandidatePrimitiveIndex(), attributes))
            query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
        return makeInvalidHit();

    TriangleHit hit;
    hit.instanceID     = GeometryInstanceID(query.CommittedInstanceID());
    hit.primitiveIndex = query.CommittedPrimitiveIndex();
    hit.barycentrics   = query.CommittedTriangleBarycentrics();

    return HitInfo(hit);
#else
    ScatterRayPayload payload = { makeInvalidHit().pack() };
    traceSceneRay(ray, RayType::Scatter, RAY_FLAG_FORCE_NON_OPAQUE, payload);

    return HitInfo(payload.packedHit);
#endif
}

SampleGenerator createPathSampleGenerator(uint2 pixel, uint width, uint sampleSeed)
{
    uint pixelIndex = pixel.x + pixel.y * width;

    return SampleGenerator(pixelIndex, sampleSeed);
}

#endif
