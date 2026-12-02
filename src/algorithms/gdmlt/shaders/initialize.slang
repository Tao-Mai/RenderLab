#include "path_pair.slang"

StructuredBuffer<float> bootstrapCdf;
RWStructuredBuffer<ExtendedPathSample> chains;
RWStructuredBuffer<uint> normalization;

[numthreads(64, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= uniforms.chainCount)
        return;

    const float total = bootstrapCdf[uniforms.bootstrapSamples - 1u];
    UniformSampleGenerator rng = UniformSampleGenerator(id.x, uniforms.seed);
    const float selection = sampleNext1D(rng) * total;
    uint lo = 0, hi = uniforms.bootstrapSamples - 1u;
    while (lo < hi)
    {
        const uint mid = (lo + hi) / 2u;
        if (bootstrapCdf[mid] <= selection)
            lo = mid + 1u;
        else
            hi = mid;
    }

    PrimarySampler sampler = PrimarySampler(id.x, bootstrapSeed(lo), true);
    chains[id.x] = evaluatePath(sampler);
    sampler.accept();
    if (id.x == 0)
    {
        normalization[0] = asuint(total / float(uniforms.bootstrapSamples));
        normalization[1] = asuint(float(uniforms.bootstrapSamples));
    }
}
