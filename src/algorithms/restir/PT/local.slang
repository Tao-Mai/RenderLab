#include "path.slang"

static const uint kPathSeedSalt = 0x7236db29u;

struct LocalUniforms
{
    uint sampleIndex;
    uint maxBounces;
    ReconnectionSettings reconnection;
};

ConstantBuffer<LocalUniforms> uniforms;
Texture2D<PackedHitInfo> vbuffer;
RWStructuredBuffer<SampleGenerator> localRngStates;
RWStructuredBuffer<PathReservoir> temporalReservoirs;

void streamCandidate(PathReservoir path, PathEndpoint endpoint, float3 throughput, float3 suffixThroughput,
    float3 lighting, inout PathReservoir selected, inout float weightSum, inout SampleGenerator rng)
{
    const float3 estimate = throughput * lighting;
    const float weight = luminance(estimate);
    if (weight <= 0.f)
        return;

    weightSum += weight;
    if (sampleNext1D(rng) * weightSum < weight)
    {
        selected = path;
        selected.endpoint = endpoint;
        selected.contribution = estimate;
        selected.suffixRadiance = suffixThroughput * lighting;
    }
}

PathReservoir sampleLocalPath(ShadingData surface, inout SampleGenerator rng)
{
    PathReservoir path = {};
    path.seed = rng.next();
    path.connectionPdf = 1.f;
    PathReservoir selected = {};
    float weightSum = 0.f;
    float3 throughput = 1.f;
    float3 suffixThroughput = 1.f;

    for (uint depth = 0; depth <= uniforms.maxBounces; ++depth)
    {
        path.depth = depth;
        if (depth > 0)
        {
            const float3 nee = sampleNeeEndpoint(surface, path.seed, depth);
            streamCandidate(path, PathEndpoint::Nee, throughput, suffixThroughput, nee, selected, weightSum, rng);
        }

        PathStep step;
        if (!tracePathStep(surface, path.seed, depth, step))
            break;

        if (depth > 0)
        {
            const float3 emission = emissionEndpoint(surface, step);
            streamCandidate(path, PathEndpoint::BsdfHit, throughput, suffixThroughput, emission, selected, weightSum, rng);
        }

        if (!step.hit.isValid() || depth == uniforms.maxBounces)
            break;

        if (path.reconnectDepth == 0)
        {
            if (canReconnect(surface, step.surface, uniforms.reconnection))
            {
                path.reconnectDepth = depth + 1u;
                path.reconnectHit = step.hit.pack();
                path.connectionPdf = step.scatter.pdf * areaConversion(surface, step.surface);
            }
        }
        else if (depth == path.reconnectDepth)
        {
            path.suffixDirection = step.scatter.wo;
            path.connectionPdf *= step.scatter.pdf;
        }
        else
            suffixThroughput *= step.scatter.weight;

        throughput *= step.scatter.weight;
        surface = step.surface;
    }

    selected.count = 1;
    if (weightSum > 0.f)
        selected.weight = weightSum / luminance(selected.contribution);

    return selected;
}

[shader("raygeneration")]
void raygenMain()
{
    const uint2 pixel = DispatchRaysIndex().xy;
    const uint2 dims = DispatchRaysDimensions().xy;
    const uint index = pixel.x + pixel.y * dims.x;
    const HitInfo hit = HitInfo(vbuffer[pixel]);
    PathReservoir result = {};
    if (hit.isValid() && uniforms.maxBounces > 0)
    {
        SampleGenerator rng = createPathSampleGenerator(pixel, dims.x, uniforms.sampleIndex ^ kPathSeedSalt);
        const ShadingData x = primarySurface(hit, gScene.camera.data.posW);
        result = sampleLocalPath(x, rng);
        localRngStates[index] = rng;
    }

    temporalReservoirs[index] = result;
}
