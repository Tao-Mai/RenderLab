#ifndef RENDERLAB_RESTIR_PT_PATH_SLANG
#define RENDERLAB_RESTIR_PT_PATH_SLANG

#include "Rendering/Lights/EmissiveUniformSampler.slang"
#include "Utils/Color/ColorHelpers.slang"
#include "algorithms/shared/shaders/path_tracing_rt.slang"
#include "algorithms/shared/shaders/path_tracer_lighting.slang"
#include "algorithms/restir/surface_reuse.slang"

enum class PathEndpoint : uint { Nee, BsdfHit };

struct PathReservoir
{
    PackedHitInfo reconnectHit;
    float3        suffixDirection;  // First direction of the fixed suffix.
    uint          reconnectDepth;   // Zero selects full random replay.
    float3        suffixRadiance;   // Incident estimate excluding the BSDF at the reconnection vertex.
    float         connectionPdf;    // Area density at the vertex, times its outgoing PDF for a fixed suffix.
    uint          seed;
    uint          depth;            // Indirect vertex where the selected light sample was generated.
    PathEndpoint  endpoint;
    uint          count;            // Number of initial path traces represented.
    float3        contribution;     // RGB estimate in the owning pixel's sampling domain.
    float         weight;           // Finalized reservoir weight.
};

struct ReconnectionSettings
{
    float minRoughness;
    float minDistance;
};

ShadingData primarySurface(HitInfo hit, float3 cameraPosition)
{
    const TriangleHit triangle = hit.getTriangleHit();
    const VertexData vertex = gScene.getVertexData(triangle);

    return gScene.materials.prepareShadingData(vertex, gScene.getMaterialID(triangle.instanceID),
        normalize(cameraPosition - vertex.posW));
}

bool isReconnectible(ShadingData sd, float minRoughness)
{
    const StandardMaterialInstance material = gScene.materials.getMaterialInstance(sd);

    return material.getProperties(sd).roughness >= minRoughness
        && (material.getLobeTypes(sd) & uint(LobeType::Delta)) == 0;
}

bool canReconnect(ShadingData from, ShadingData to, ReconnectionSettings settings)
{
    const float3 edge = to.posW - from.posW;

    return dot(edge, edge) > settings.minDistance * settings.minDistance
        && isReconnectible(from, settings.minRoughness) && isReconnectible(to, settings.minRoughness);
}

struct PathStep
{
    BSDFSample  scatter;
    RayDesc     ray;
    HitInfo     hit;
    ShadingData surface;
};

// Fix the random dimensions per depth. NEE, reservoir selection and visibility
// do not advance the BSDF stream during either initial tracing or replay.
bool tracePathStep(ShadingData sd, uint seed, uint depth, out PathStep step)
{
    step = {};
    SampleGenerator rng = SampleGenerator(seed, 2u * depth);
    const StandardMaterialInstance material = gScene.materials.getMaterialInstance(sd);
    if (!material.sample(sd, rng, step.scatter))
        return false;

    // For continuous directions use the marginal BSDF proposal, including all lobes.
    if (!step.scatter.isLobe(LobeType::Delta))
    {
        if (step.scatter.pdf <= 0.f)
            return false;

        step.scatter.weight = material.eval(sd, step.scatter.wo, rng) / step.scatter.pdf;
    }

    step.ray = makeScatterRay(sd, step.scatter);
    step.hit = traceScatterRay(step.ray);
    if (step.hit.isValid())
        step.surface = loadShadingData(step.hit, step.ray.Origin, step.ray.Direction);

    return true;
}

float3 sampleNeeEndpoint(ShadingData sd, uint seed, uint depth)
{
    SampleGenerator rng = SampleGenerator(seed, 2u * depth + 1u);

    return evalDirectLighting(EnvMapSampler(), EmissiveUniformSampler(), sd,
        gScene.materials.getMaterialInstance(sd), true, rng);
}

float3 emissionEndpoint(ShadingData sd, PathStep step)
{
    const float3 emission = step.hit.isValid()
        ? gScene.materials.getMaterialInstance(step.surface).getProperties(step.surface).emission
        : EnvMapSampler().eval(step.ray.Direction);
    if (!any(emission > 0.f))
        return 0.f;

    const BSDFProperties props = gScene.materials.getMaterialInstance(sd).getProperties(sd);
    const float mis = evalEmissionMisWeight(EnvMapSampler(), EmissiveUniformSampler(), sd,
        props.guideNormal, !props.isTransmissive, step.ray, step.hit, step.surface, step.scatter.pdf);

    return step.scatter.weight * emission * mis;
}

float areaConversion(ShadingData from, ShadingData to)
{
    const float3 edge = to.posW - from.posW;
    const float distanceSquared = dot(edge, edge);

    return abs(dot(to.faceN, edge * rsqrt(distanceSquared))) / distanceSquared;
}

#endif
