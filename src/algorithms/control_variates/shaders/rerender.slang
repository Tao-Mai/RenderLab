#include "reconstruct_common.slang"

struct RerenderParams
{
    StatisticsParams stats;
    uint             controlSampleCount;
    uint             reconstruction;
    uint             prefilter;
};

ConstantBuffer<RerenderParams>          params;
StructuredBuffer<SampleMoments>         moments;
StructuredBuffer<SampleMoments>         controlMoments;
[format("rgba32f")] RWTexture2D<float4> outputImage;

static const uint kFilterRadius     = 1;
static const uint kEditedSource     = 0;
static const uint kControlSource    = 1;
static const uint kDifferenceSource = 2;
static const uint kReferenceSource  = 3;

void loadRerenderStatistics(uint2 pixel, uint source, out float3 mean, out float3 variance)
{
    const bool          reference = source == kReferenceSource;
    const uint          count     = reference ? params.controlSampleCount : params.stats.sampleCount;
    const SampleMoments value     = reference
        ? loadMoments(controlMoments, pixel, params.stats.frameDim, count, params.stats.halfIndex, params.stats.crossWeight, true)
        : loadMoments(moments, pixel, params.stats.frameDim, count, params.stats.halfIndex, params.stats.crossWeight, true);
    const float3 m2              = source == kControlSource ? value.m2H : (source == kDifferenceSource ? value.m2D : value.m2F);
    mean                         = source == kControlSource ? value.meanH : (source == kDifferenceSource ? value.meanD : value.meanF);
    const uint   statisticsCount = estimatorSampleCount(count, params.stats.halfIndex, params.stats.crossWeight, true);
    const uint   targetCount     = estimatorSampleCount(count, params.stats.halfIndex, params.stats.crossWeight, false);
    variance                     = meanVariance(m2, statisticsCount) * (float(statisticsCount) / float(targetCount));
}

float patchWeight(uint2 center, uint2 neighbor, uint source)
{
    float     distance       = 0.0;
    uint      componentCount = 0u;
    const int radius         = int(kFilterRadius);
    for (int y = -radius; y <= radius; ++y)
    {
        for (int x = -radius; x <= radius; ++x)
        {
            const int2 a = int2(center) + int2(x, y);
            const int2 b = int2(neighbor) + int2(x, y);
            if (!insideImage(a, params.stats.frameDim) || !insideImage(b, params.stats.frameDim))
                continue;

            float3 meanA, varianceA, meanB, varianceB;
            loadRerenderStatistics(uint2(a), source, meanA, varianceA);
            loadRerenderStatistics(uint2(b), source, meanB, varianceB);
            const float3 delta       = meanA - meanB;
            const float3 uncertainty = varianceA + varianceB;
            for (uint channel = 0u; channel < 3u; ++channel)
            {
                const float squaredDifference = delta[channel] * delta[channel];
                if (uncertainty[channel] == 0.0)
                {
                    if (squaredDifference != 0.0)
                        return 0.0;
                }
                else
                    distance += max(0.0, squaredDifference / uncertainty[channel] - 1.0);
                ++componentCount;
            }
        }
    }

    return exp(-distance / float(componentCount));
}

float3 filteredVariance(uint2 pixel, uint source)
{
    float3 mean, variance;
    loadRerenderStatistics(pixel, source, mean, variance);
    if (params.prefilter == 0u)
        return variance;

    float3    sum       = float3(0.0);
    float     weightSum = 0.0;
    const int radius    = int(kFilterRadius);
    for (int y = -radius; y <= radius; ++y)
    {
        for (int x = -radius; x <= radius; ++x)
        {
            const int2 neighbor = int2(pixel) + int2(x, y);
            if (!insideImage(neighbor, params.stats.frameDim))
                continue;

            const float weight = patchWeight(pixel, uint2(neighbor), source);
            loadRerenderStatistics(uint2(neighbor), source, mean, variance);
            sum += weight * variance;
            weightSum += weight;
        }
    }

    return sum / weightSum;
}

float controlWeight(float varianceF, float varianceH, float varianceD, float varianceReference, float sampleWeight)
{
    if (varianceF == 0.0 && varianceD == 0.0)
        return sampleWeight;

    const float varianceCv = varianceD + varianceReference;
    const float covariance = 0.5 * (varianceF - varianceH + varianceD);
    if (covariance * covariance > varianceF * varianceCv)
        return varianceF / (varianceF + varianceCv);

    // Eq. 11 specialized to two estimators, with Eqs. 14-16. The denominator
    // simplifies to Var(H1)+Var(H0), avoiding cancellation in a+b-2*c.
    const float denominator = varianceH + varianceReference;
    if (denominator == 0.0)
        return sampleWeight;

    return (varianceF - covariance) / denominator;
}

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    const uint2 pixel = id.xy;
    if (any(pixel >= params.stats.frameDim))
        return;

    const SampleMoments value = loadMoments(
        moments, pixel, params.stats.frameDim, params.stats.sampleCount, params.stats.halfIndex, params.stats.crossWeight, false
    );
    if (params.reconstruction == kPrimalReconstruction)
    {
        outputImage[pixel] = float4(value.meanF, 1.0);

        return;
    }

    const SampleMoments reference = loadMoments(
        controlMoments,
        pixel,
        params.stats.frameDim,
        params.controlSampleCount,
        params.stats.halfIndex,
        params.stats.crossWeight,
        false
    );
    const float3 controlEstimate = value.meanD + reference.meanF;
    if (params.reconstruction == kUniformReconstruction)
    {
        outputImage[pixel] = float4(0.5 * (controlEstimate + value.meanF), 1.0);

        return;
    }

    const float3 varianceF         = filteredVariance(pixel, kEditedSource);
    const float3 varianceH         = filteredVariance(pixel, kControlSource);
    const float3 varianceD         = filteredVariance(pixel, kDifferenceSource);
    const float3 varianceReference = filteredVariance(pixel, kReferenceSource);
    const float  referenceCount    = float(
        estimatorSampleCount(params.controlSampleCount, params.stats.halfIndex, params.stats.crossWeight, false)
    );
    const float targetCount  = float(
        estimatorSampleCount(params.stats.sampleCount, params.stats.halfIndex, params.stats.crossWeight, false)
    );
    const float sampleWeight = referenceCount / (referenceCount + targetCount);
    float3      weight;
    for (uint channel = 0u; channel < 3u; ++channel)
        weight[channel] = controlWeight(
            varianceF[channel], varianceH[channel], varianceD[channel], varianceReference[channel], sampleWeight
        );

    // Keep signed estimates and weights: negative weights exploit anticorrelation.
    outputImage[pixel] = float4(weight * controlEstimate + (1.0 - weight) * value.meanF, 1.0);
}
