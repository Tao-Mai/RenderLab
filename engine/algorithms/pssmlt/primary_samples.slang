#ifndef RENDERLAB_PSSMLT_PRIMARY_SAMPLES_SLANG
#define RENDERLAB_PSSMLT_PRIMARY_SAMPLES_SLANG

#include "Utils/Sampling/UniformSampleGenerator.slang"

static const uint kCameraDimensions = 2;
static const uint kLightDimensions = 4;
static const uint kBsdfDimensions = 4;
static const uint kRouletteDimensions = 1;
static const uint kDimensionsPerBounce = kLightDimensions + kBsdfDimensions + kRouletteDimensions;
static const uint kBsdfDimensionOffset = kLightDimensions;
static const uint kRouletteDimensionOffset = kLightDimensions + kBsdfDimensions;
static const uint kPrimaryMask = 0x00ffffffu;
static const float kPrimaryScale = 16777216.0;

struct PssMltUniforms
{
    uint2 frameDim;
    uint maxBounces;
    uint chainCount;
    uint bootstrapSamples;
    uint mutationsPerFrame;
    uint frameIndex;
    uint seed;
    uint useRussianRoulette;
    uint combineLargeSteps;
    float largeStepProbability;
    float minStep;
    float maxStep;
};

ConstantBuffer<PssMltUniforms> uniforms;
RWStructuredBuffer<float> primarySamples;

uint hashBits(uint value)
{
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;

    return value;
}

uint primaryDimensionCount()
{
    return kCameraDimensions + kDimensionsPerBounce * (uniforms.maxBounces + 1u);
}

uint bootstrapSeed(uint index)
{
    return hashBits(index ^ hashBits(uniforms.seed));
}

// The path-length bound makes the primary vector finite. Eagerly updating all
// its coordinates on acceptance is equivalent to the paper's lazy catch-up,
// without timestamps or rollback storage. Evaluation never modifies the state.
struct PrimarySampler : ISampleGenerator
{
    uint chain;
    uint proposalSeed;
    uint dimension;
    bool largeStep;

    __init(uint chain, uint proposalSeed, bool largeStep)
    {
        this.chain = chain;
        this.proposalSeed = proposalSeed;
        this.dimension = 0;
        this.largeStep = largeStep;
    }

    float value(uint index)
    {
        const uint bits = hashBits(proposalSeed ^ hashBits(index));
        const float u = float(bits >> 8u) / kPrimaryScale;
        if (largeStep)
            return u;

        // Section 6: log-uniform magnitude, independent equiprobable sign.
        const float magnitude = uniforms.maxStep * exp(log(uniforms.minStep / uniforms.maxStep) * u);
        const uint step = uint(magnitude * kPrimaryScale);
        const uint previous = uint(primarySamples[chain * primaryDimensionCount() + index] * kPrimaryScale);

        // Integer torus arithmetic preserves forward/reverse symmetry exactly
        // on the 24-bit grid used by sampleNext1D(), including wraparound.
        const uint mutated = ((bits & 1u) != 0 ? previous + step : previous - step) & kPrimaryMask;

        return float(mutated) / kPrimaryScale;
    }

    [mutating]
    uint next()
    {
        const float sample = value(dimension++);

        return uint(sample * kPrimaryScale) << 8u;
    }

    void accept()
    {
        for (uint index = 0; index < primaryDimensionCount(); ++index)
            primarySamples[chain * primaryDimensionCount() + index] = value(index);
    }
};

#endif
