#include "algorithms/shared/shaders/atomics.slang"
#include "path_sample.slang"
#include "splat_layout.slang"

RWStructuredBuffer<PssMltSample> chains;
RWStructuredBuffer<uint> splats;
StructuredBuffer<uint> normalization;
RWStructuredBuffer<uint> normalizationBatch;

void deposit(PssMltSample sample, float weight, float visitProbability)
{
    const uint index = sample.pixel * kSplatChannels;
    for (uint channel = 0; channel < 3; ++channel)
        atomicAddFloat(splats, index + kRadianceChannel + channel, sample.radiance[channel] * weight);

    atomicAddFloat(splats, index + kDensityChannel, visitProbability);
}

void depositMutation(PssMltSample current, PssMltSample proposal, float acceptance, bool largeStep, float normalizer)
{
    float currentWeight = 0.0;
    float proposalWeight = 0.0;
    if (normalizer == 0.0)
    {
        // No positive independent sample has been observed yet, so I/b is
        // undefined. Use the independently generated large proposals alone:
        // E[1_large F*/p_large] = integral F*. Their targets also initialize b.
        proposalWeight = largeStep ? 1.0 / uniforms.largeStepProbability : 0.0;
    }
    else if (uniforms.combineLargeSteps != 0)
    {
        // Section 5, equations (1)-(2): one expected Metropolis observation
        // and p_large independent observations per mutation. Rejected large
        // proposals still carry their complete independent-sample weight.
        currentWeight = (1.0 - acceptance) / (current.target / normalizer + uniforms.largeStepProbability);
        proposalWeight = (acceptance + float(largeStep)) / (proposal.target / normalizer + uniforms.largeStepProbability);
    }
    else
    {
        currentWeight = current.target > 0.0 ? (1.0 - acceptance) * normalizer / current.target : 0.0;
        proposalWeight = proposal.target > 0.0 ? acceptance * normalizer / proposal.target : 0.0;
    }

    // Mean-value substitution deposits both states before the accept decision.
    deposit(current, currentWeight, 1.0 - acceptance);
    deposit(proposal, proposalWeight, acceptance);
}

[numthreads(64, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= uniforms.chainCount)
        return;

    PssMltSample current = chains[id.x];
    const float normalizer = asfloat(normalization[0]);
    UniformSampleGenerator rng = UniformSampleGenerator(id.x, hashBits(uniforms.frameIndex ^ hashBits(uniforms.seed)));
    float targetSum = 0.0;
    uint largeStepCount = 0;
    for (uint iteration = 0; iteration < uniforms.mutationsPerFrame; ++iteration)
    {
        const bool largeStep = sampleNext1D(rng) < uniforms.largeStepProbability;
        PrimarySampler sampler = PrimarySampler(id.x, rng.next(), largeStep);
        const PssMltSample proposal = evaluatePath(sampler);
        if (largeStep)
        {
            targetSum += proposal.target;
            ++largeStepCount;
        }

        const float acceptance = current.target > 0.0 ? min(1.0, proposal.target / current.target) : 1.0;
        depositMutation(current, proposal, acceptance, largeStep, normalizer);
        if (sampleNext1D(rng) < acceptance)
        {
            sampler.accept();
            current = proposal;
        }
    }
    chains[id.x] = current;

    // Count all independent proposals, including zero/rejected ones. The next
    // dispatch updates b for the next frame; already weighted splats stay fixed.
    atomicAddFloat(normalizationBatch, 0, targetSum);
    InterlockedAdd(normalizationBatch[1], largeStepCount);
}
