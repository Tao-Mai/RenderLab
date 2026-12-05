#include "path_sample.slang"

StructuredBuffer<float> bootstrapCdf;
RWStructuredBuffer<PssMltSample> chains;
RWStructuredBuffer<uint> normalization;

[numthreads(64, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= uniforms.chainCount)
        return;

    const float total = bootstrapCdf[uniforms.bootstrapSamples - 1u];
    UniformSampleGenerator rng = UniformSampleGenerator(id.x, uniforms.seed);
    const float selection = sampleNext1D(rng) * total;
    uint lo = 0;
    uint hi = uniforms.bootstrapSamples - 1u;
    while (lo < hi)
    {
        const uint mid = (lo + hi) / 2u;
        if (bootstrapCdf[mid] <= selection)
            lo = mid + 1u;
        else
            hi = mid;
    }

    // A zero bootstrap has no importance distribution. Start independent
    // chains; subsequent large proposals still estimate both the image and b.
    const uint initialSeed = total > 0.0 ? bootstrapSeed(lo) : rng.next();
    PrimarySampler sampler = PrimarySampler(id.x, initialSeed, true);
    chains[id.x] = evaluatePath(sampler);
    sampler.accept();
    if (id.x == 0)
    {
        normalization[0] = asuint(total / float(uniforms.bootstrapSamples));
        normalization[1] = asuint(float(uniforms.bootstrapSamples));
    }
}
