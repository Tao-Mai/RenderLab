#ifndef RENDERLAB_PATH_REUSE_SLANG
#define RENDERLAB_PATH_REUSE_SLANG

#include "Rendering/Lights/EmissiveUniformSampler.slang"
#include "algorithms/shared/shaders/path_tracing_inline.slang"
#include "algorithms/shared/shaders/path_tracer_lighting.slang"

#ifndef PATH_REUSE_GROUP_SIZE
#define PATH_REUSE_GROUP_SIZE 16
#endif

#ifndef PATH_REUSE_TILE_SIDE
#define PATH_REUSE_TILE_SIDE 4
#endif

static const uint kGroupSize = PATH_REUSE_GROUP_SIZE;
static const uint kTileSide = PATH_REUSE_TILE_SIDE;
static const uint kThreadsPerAxis = 8;
static const uint kThreadCount = kThreadsPerAxis * kThreadsPerAxis;

struct PathReuseUniforms
{
    uint maxBounces;
    uint sampleIndex;
    uint2 frameDim;
    uint lightSampleCount;
    uint groupSize;
    uint useNRooks;
    uint2 tileOffset;
};

ConstantBuffer<PathReuseUniforms> uniforms;
Texture2D<PackedHitInfo> vbuffer;

// The incident estimate at y is split so that emission at z can be weighted
// with the BSDF PDF for the new x -> y direction. No prefix throughput is stored.
struct PathReuseSample
{
    PackedHitInfo secondaryHit;
    float3 scatterDirection;
    uint hasScatter;
    float3 continuation;
    float emissionLightPdf;
    float3 emission;
    uint reserved;
};

struct ReuseLightSample
{
    float3 direction;
    float pdf;
    float3 weightedRadiance;  // Visible incident radiance divided by the light PDF.
    uint bsdfMis;
};

float3 sampleWeight(const ShadingData sd, const StandardMaterialInstance mi,
    const BSDFSample sample, inout SampleGenerator sg)
{
    // StandardMaterial samples a lobe but reports the marginal continuous PDF.
    // Reconnection MIS therefore also needs the full continuous BSDF numerator.
    return sample.isLobe(LobeType::Delta) ? sample.weight : mi.eval(sd, sample.wo, sg) / sample.pdf;
}

ShadingData primaryShadingData(uint2 pixel, HitInfo hit)
{
    const RayDesc ray = gScene.camera.computeRayPinhole(pixel, uniforms.frameDim).toRayDesc();

    return loadShadingData(hit, ray.Origin, ray.Direction);
}

#endif
