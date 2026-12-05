#include "shift.slang"

static const uint kMaxHistoryLength = 20;

struct TemporalUniforms
{
    ReconnectionSettings reconnection;
};

ConstantBuffer<TemporalUniforms> uniforms;
Texture2D<PackedHitInfo> vbuffer;
Texture2D<PackedHitInfo> previousVbuffer;
StructuredBuffer<PathReservoir> history;
StructuredBuffer<SampleGenerator> localRngStates;
RWStructuredBuffer<PathReservoir> temporalReservoirs;

[shader("raygeneration")]
void raygenMain()
{
    const uint2 pixel = DispatchRaysIndex().xy;
    const uint2 dims = DispatchRaysDimensions().xy;
    const uint index = pixel.x + pixel.y * dims.x;
    const PathReservoir local = temporalReservoirs[index];
    if (local.count == 0)
        return;

    const HitInfo hit = HitInfo(vbuffer[pixel]);
    const ShadingData x = primarySurface(hit, gScene.camera.data.posW);
    SampleGenerator rng = localRngStates[index];
    uint historyIndex;
    HitInfo previousHit;
    if (!findHistorySurface(previousVbuffer, hit, x.frame.N, dims, historyIndex, previousHit, rng))
        return;

    PathReservoir source = history[historyIndex];
    source.count = min(source.count, kMaxHistoryLength);
    const ShadingData previous = primarySurface(previousHit, gScene.camera.data.prevPosW);
    temporalReservoirs[index] = mergePaths(x, local, previous, source, uniforms.reconnection, rng);
}
