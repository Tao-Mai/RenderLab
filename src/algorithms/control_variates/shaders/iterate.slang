#include "reconstruct_common.slang"

struct IterateParams
{
    StatisticsParams stats;
    uint             reconstruction;
    float            varianceScale;
};

ConstantBuffer<IterateParams>           params;
StructuredBuffer<SampleMoments>         moments;
Texture2D<float4>                       inputImage;
[format("rgba32f")] RWTexture2D<float4> outputImage;
[format("rgba32f")] RWTexture2D<float4> varianceImage;

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    const uint2 pixel = id.xy;
    if (any(pixel >= params.stats.frameDim))
        return;

    float3 values[5];
    float3 variances[5];
    values[0]              = inputImage[pixel].rgb;
    variances[0]           = params.varianceScale * varianceImage[pixel].rgb;
    float3 minimumVariance = variances[0];
    for (uint i = 0u; i < 4u; ++i)
    {
        const int2 neighbor = int2(pixel) + kNeighborOffsets[i];
        values[i + 1u]      = values[0];
        variances[i + 1u]   = variances[0];
        if (insideImage(neighbor, params.stats.frameDim))
        {
            float3 difference, edgeVariance;
            loadEdge(moments, params.stats, pixel, i, difference, edgeVariance);
            values[i + 1u] = inputImage[uint2(neighbor)].rgb + difference;
            // Eq. 23 uses the CENTER variance, not the neighbor color variance.
            variances[i + 1u] += edgeVariance;
        }
        minimumVariance = min(minimumVariance, variances[i + 1u]);
    }

    float3 sum       = float3(0.0);
    float3 weightSum = float3(0.0);
    for (uint i = 0u; i < 5u; ++i)
    {
        float3 weight = float3(1.0);
        if (params.reconstruction != kUniformReconstruction)
        {
            for (uint channel = 0u; channel < 3u; ++channel)
            {
                // Exact zero-variance limit: only deterministic candidates contribute.
                weight[channel] = minimumVariance[channel] == 0.0
                    ? float(variances[i][channel] == 0.0)
                    : minimumVariance[channel] / variances[i][channel];
            }
        }
        sum += weight * values[i];
        weightSum += weight;
    }

    outputImage[pixel] = float4(sum / weightSum, 1.0);
}
