#include "reconstruct_common.slang"

struct PoissonParams
{
    StatisticsParams stats;
    float            poissonAlpha;
};

ConstantBuffer<PoissonParams>           params;
StructuredBuffer<SampleMoments>         moments;
Texture2D<float4>                       inputImage;
[format("rgba32f")] RWTexture2D<float4> outputImage;
[format("rgba32f")] RWTexture2D<float4> varianceImage;

float3 gradientConfidence(float3 centerVariance, float3 neighborVariance, float3 edgeVariance)
{
    float3 confidence;
    for (uint channel = 0u; channel < 3u; ++channel)
    {
        if (edgeVariance[channel] == 0.0)
            confidence[channel] = 1.0;
        else
            confidence[channel] = min(
                centerVariance[channel] / (centerVariance[channel] + edgeVariance[channel]),
                neighborVariance[channel] / (neighborVariance[channel] + edgeVariance[channel])
            );
    }

    return confidence;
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
    const float3 centerVariance = varianceImage[pixel].rgb;
    float3       diagonal       = float3(params.poissonAlpha * params.poissonAlpha);
    float3       rhs            = diagonal * value.meanF;
    for (uint i = 0u; i < 4u; ++i)
    {
        const int2 neighbor = int2(pixel) + kNeighborOffsets[i];
        if (!insideImage(neighbor, params.stats.frameDim))
            continue;

        float3 difference, edgeVariance;
        loadEdge(moments, params.stats, pixel, i, difference, edgeVariance);
        // The printed Eq. 32 reverses the ratios relative to Eq. 10 and its prose.
        // Use relative PRECISION here: noisier gradients receive lower confidence.
        // The minimum of the two endpoint ratios gives one symmetric edge weight.
        const float3 weight = gradientConfidence(
            centerVariance, varianceImage[uint2(neighbor)].rgb, edgeVariance
        );
        rhs += weight * (inputImage[uint2(neighbor)].rgb + difference);
        diagonal += weight;
    }

    outputImage[pixel] = float4(rhs / diagonal, 1.0);
}
