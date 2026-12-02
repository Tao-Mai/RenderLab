#ifndef RENDERLAB_GDMLT_PRIMARY_SAMPLES_SLANG
#define RENDERLAB_GDMLT_PRIMARY_SAMPLES_SLANG

#include "Utils/Sampling/UniformSampleGenerator.slang"

static const uint kDimensionsPerVertex = 8;
static const uint kPathDimensions = 5;
static const float kUint24Scale = 16777216.0;

struct GdMltUniforms
{
    uint2 frameDim;
    uint maxPathLength;
    uint chainCount;
    uint bootstrapSamples;
    uint mutationsPerFrame;
    uint frameIndex;
    uint seed;
    uint separateDirect;
    float largeStepProbability;
    float minStep;
    float maxStep;
    float alpha;
};

ConstantBuffer<GdMltUniforms> uniforms;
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
    return kPathDimensions + kDimensionsPerVertex * uniforms.maxPathLength;
}

uint bootstrapSeed(uint index)
{
    return hashBits(index ^ hashBits(uniforms.seed));
}

// Eager, fixed-dimensional PSS mutations. Rejected proposals never write the
// primary vector; accepting a proposal replays exactly the same random offsets.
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
        const float u = float(bits >> 8u) / kUint24Scale;
        if (largeStep)
            return u;

        const float magnitude = uniforms.maxStep * exp(log(uniforms.minStep / uniforms.maxStep) * u);
        const float previous = primarySamples[chain * primaryDimensionCount() + index];
        const uint step = uint(magnitude * kUint24Scale);
        const uint previousBits = uint(previous * kUint24Scale);
        const uint nextBits = ((bits & 1u) != 0 ? previousBits + step : previousBits - step) & 0x00ffffffu;

        return float(nextBits) / kUint24Scale;
    }

    [mutating]
    uint next()
    {
        const float sample = value(dimension++);

        return uint(sample * kUint24Scale) << 8u;
    }

    void accept()
    {
        for (uint index = 0; index < primaryDimensionCount(); ++index)
            primarySamples[chain * primaryDimensionCount() + index] = float(uint(value(index) * kUint24Scale)) / kUint24Scale;
    }
};

#endif
