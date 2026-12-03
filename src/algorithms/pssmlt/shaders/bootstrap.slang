#include "path_sample.slang"

RWStructuredBuffer<float> bootstrapCdf;

[numthreads(64, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= uniforms.bootstrapSamples)
        return;

    PrimarySampler sampler = PrimarySampler(0, bootstrapSeed(id.x), true);
    bootstrapCdf[id.x] = evaluatePath(sampler).target;
}
