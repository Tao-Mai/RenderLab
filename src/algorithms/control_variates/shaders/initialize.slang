#include "reconstruct_common.slang"

ConstantBuffer<StatisticsParams>        params;
StructuredBuffer<SampleMoments>         moments;
[format("rgba32f")] RWTexture2D<float4> outputImage;
[format("rgba32f")] RWTexture2D<float4> varianceImage;

float3 primalVariance(uint2 pixel)
{
    const SampleMoments statistics = loadMoments(
        moments, pixel, params.frameDim, params.sampleCount, params.halfIndex, params.crossWeight, true
    );

    return meanVariance(
        statistics.m2F, estimatorSampleCount(params.sampleCount, params.halfIndex, params.crossWeight, true)
    );
}

float3 medianPrimalVariance(uint2 pixel)
{
    float3 variances[5];
    variances[0] = primalVariance(pixel);
    for (uint i = 0u; i < 4u; ++i)
    {
        const int2 neighbor = int2(pixel) + kNeighborOffsets[i];
        variances[i + 1u]   = insideImage(neighbor, params.frameDim) ? primalVariance(uint2(neighbor)) : variances[0];
    }

    // A componentwise five-element sorting network also handles self neighbors at borders.
    for (uint i = 1u; i < 5u; ++i)
    {
        for (uint j = i; j > 0u; --j)
        {
            const float3 low  = min(variances[j - 1u], variances[j]);
            const float3 high = max(variances[j - 1u], variances[j]);
            variances[j - 1u] = low;
            variances[j]      = high;
        }
    }

    return variances[2];
}

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    const uint2 pixel = id.xy;
    if (any(pixel >= params.frameDim))
        return;

    const SampleMoments value = loadMoments(
        moments, pixel, params.frameDim, params.sampleCount, params.halfIndex, params.crossWeight, false
    );
    outputImage[pixel]   = float4(value.meanF, 1.0);
    varianceImage[pixel] = float4(medianPrimalVariance(pixel), 0.0);
}
