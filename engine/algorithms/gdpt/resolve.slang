#include "sample_layout.slang"

struct ResolveParams
{
    uint2 frameDim;
    float batchScale;
    float batchWeight;
};

ConstantBuffer<ResolveParams>           params;
StructuredBuffer<GradientPathSample>    pathSamples;
[format("rgba32f")] RWTexture2D<float4> primal;
[format("rgba32f")] RWTexture2D<float4> gradientX;
[format("rgba32f")] RWTexture2D<float4> gradientY;
[format("rgba32f")] RWTexture2D<float4> direct;

void accumulateBatch(RWTexture2D<float4> image, uint2 pixel, float3 sum)
{
    const float3 value = sum * params.batchScale;
    const float3 mean = params.batchWeight == 1.0 ? value : lerp(image[pixel].rgb, value, params.batchWeight);
    image[pixel] = float4(mean, 1.0);
}

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    const uint2 pixel = id.xy;
    if (any(pixel >= params.frameDim))
        return;

    const uint               index      = pixel.x + pixel.y * params.frameDim.x;
    const GradientPathSample sample     = pathSamples[index];
    float3                   horizontal = 0.0;
    float3                   vertical   = 0.0;

    // Each edge joins the two MIS terms from Eq. (9). Both are oriented
    // away from their source pixel, so reverse the term from the far endpoint.
    if (pixel.x + 1u < params.frameDim.x)
        horizontal = sample.right - pathSamples[index + 1u].left;
    if (pixel.y + 1u < params.frameDim.y)
        vertical = sample.down - pathSamples[index + params.frameDim.x].up;

    accumulateBatch(primal, pixel, sample.primal);
    accumulateBatch(gradientX, pixel, horizontal);
    accumulateBatch(gradientY, pixel, vertical);
    accumulateBatch(direct, pixel, sample.direct);
}
