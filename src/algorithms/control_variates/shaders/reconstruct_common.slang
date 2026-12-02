#ifndef RENDERLAB_CONTROL_VARIATE_RECONSTRUCT_COMMON_SLANG
#define RENDERLAB_CONTROL_VARIATE_RECONSTRUCT_COMMON_SLANG

#include "moments.slang"

static const int2 kNeighborOffsets[4] = {
    int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)
};
static const uint kUniformReconstruction = 1;
static const uint kPrimalReconstruction  = 3;

struct StatisticsParams
{
    uint2 frameDim;
    uint  sampleCount;
    uint  halfIndex;
    uint  crossWeight;
};

uint halfSampleCount(uint count, uint half)
{
    return count / 2u + uint(half == 0u && (count & 1u) != 0u);
}

uint estimatorSampleCount(uint count, uint halfIndex, uint crossWeight, bool statistics)
{
    const uint selectedHalf = statistics ? 1u - halfIndex : halfIndex;

    return crossWeight != 0u ? halfSampleCount(count, selectedHalf) : count;
}

SampleMoments loadMoments(
    StructuredBuffer<SampleMoments> source,
    uint2                           pixel,
    uint2                           frameDim,
    uint                            count,
    uint                            halfIndex,
    uint                            crossWeight,
    bool                            statistics
)
{
    const uint index = 2u * (pixel.x + frameDim.x * pixel.y);
    if (crossWeight != 0u)
        return source[index + (statistics ? 1u - halfIndex : halfIndex)];

    const SampleMoments a          = source[index];
    const SampleMoments b          = source[index + 1u];
    const float         countA     = float(halfSampleCount(count, 0u));
    const float         countB     = float(halfSampleCount(count, 1u));
    const float         fractionB  = countB / float(count);
    const float         correction = countA * fractionB;
    const float3        deltaF     = b.meanF - a.meanF;
    const float3        deltaH     = b.meanH - a.meanH;
    const float3        deltaD     = b.meanD - a.meanD;

    SampleMoments merged;
    merged.meanF = a.meanF + fractionB * deltaF;
    merged.meanH = a.meanH + fractionB * deltaH;
    merged.meanD = a.meanD + fractionB * deltaD;
    merged.m2F   = a.m2F + b.m2F + correction * deltaF * deltaF;
    merged.m2H   = a.m2H + b.m2H + correction * deltaH * deltaH;
    merged.m2D   = a.m2D + b.m2D + correction * deltaD * deltaD;

    return merged;
}

float3 meanVariance(float3 m2, uint count)
{
    // Welford M2 stores the sample sum of squares, not the variance of the mean.
    return max(m2, float3(0.0)) / (float(count) * float(count - 1u));
}

bool insideImage(int2 pixel, uint2 frameDim)
{
    return all(pixel >= 0) && all(pixel < int2(frameDim));
}

void loadEdge(
    StructuredBuffer<SampleMoments> source,
    StatisticsParams                stats,
    uint2                           pixel,
    uint                            neighborIndex,
    out float3                      difference,
    out float3                      variance
)
{
    const bool          horizontal = neighborIndex < 2u;
    const bool          negative   = (neighborIndex & 1u) == 0u;
    const uint2         edge       = negative ? uint2(int2(pixel) + kNeighborOffsets[neighborIndex]) : pixel;
    const SampleMoments value      = loadMoments(source, edge, stats.frameDim, stats.sampleCount, stats.halfIndex, stats.crossWeight, false);
    const SampleMoments statistics = loadMoments(source, edge, stats.frameDim, stats.sampleCount, stats.halfIndex, stats.crossWeight, true);
    difference                     = (negative ? 1.0 : -1.0) * (horizontal ? value.meanH : value.meanD);
    variance                       = meanVariance(
        horizontal ? statistics.m2H : statistics.m2D,
        estimatorSampleCount(stats.sampleCount, stats.halfIndex, stats.crossWeight, true)
    );
}

#endif
