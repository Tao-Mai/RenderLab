#include "algorithms/shared/shaders/atomics.slang"
#include "path_pair.slang"
#include "splat_layout.slang"

RWStructuredBuffer<ExtendedPathSample> chains;
RWStructuredBuffer<uint> splats;
RWStructuredBuffer<uint> normalizationBatch;

void deposit(ExtendedPathSample sample, float probability)
{
    if (sample.target == 0.0 || probability == 0.0)
        return;

    const float weight = probability / sample.target;
    for (uint channel = 0; channel < 3; ++channel)
    {
        atomicAddFloat(splats, sample.pixel * kSplatChannels + kPrimalChannel + channel, sample.primal[channel] * weight);
        const uint gradientChannel = sample.axis == 0 ? kGradientXChannel : kGradientYChannel;
        atomicAddFloat(splats, sample.gradientPixel * kSplatChannels + gradientChannel + channel, sample.gradient[channel] * weight);
    }
    atomicAddFloat(splats, sample.pixel * kSplatChannels + kDensityChannel, probability);
}

[numthreads(64, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= uniforms.chainCount)
        return;

    ExtendedPathSample current = chains[id.x];
    UniformSampleGenerator rng = UniformSampleGenerator(id.x, hashBits(uniforms.frameIndex ^ hashBits(uniforms.seed)));
    float targetSum = 0.0;
    uint largeStepCount = 0;
    for (uint iteration = 0; iteration < uniforms.mutationsPerFrame; ++iteration)
    {
        const bool largeStep = sampleNext1D(rng) < uniforms.largeStepProbability;
        PrimarySampler sampler = PrimarySampler(id.x, rng.next(), largeStep);
        const ExtendedPathSample proposal = evaluatePath(sampler);
        if (largeStep)
        {
            targetSum += proposal.target;
            ++largeStepCount;
        }
        const float acceptance = current.target > 0.0 ? min(1.0, proposal.target / current.target) : 1.0;
        // Rao-Blackwellized splats include rejected states. Counting only accepted
        // proposals instead samples target * acceptance and biases the image.
        deposit(current, 1.0 - acceptance);
        deposit(proposal, acceptance);
        if (sampleNext1D(rng) < acceptance)
        {
            sampler.accept();
            current = proposal;
        }
    }
    chains[id.x] = current;
    // Independent large proposals refine the normalizer, including when the
    // bootstrap missed all light-carrying paths. Zero-valued proposals count too.
    atomicAddFloat(normalizationBatch, 0, targetSum);
    InterlockedAdd(normalizationBatch[1], largeStepCount);
}
