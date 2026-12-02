#include "splat_layout.slang"

struct ResolveParams
{
    uint2 frameDim;
    float mutationCount;
};

ConstantBuffer<ResolveParams>           params;
StructuredBuffer<uint>                  splats;
StructuredBuffer<uint>                  normalization;
[format("rgba32f")] RWTexture2D<float4> primal;
[format("rgba32f")] RWTexture2D<float4> gradientX;
[format("rgba32f")] RWTexture2D<float4> gradientY;
[format("rgba32f")] RWTexture2D<float4> sampleDensity;

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= params.frameDim))
        return;

    const uint  index      = (id.x + id.y * params.frameDim.x) * kSplatChannels;
    const float normalizer = asfloat(normalization[0]);
    // Four uniformly proposed shift directions; primal already carries 1/4.
    const float scale = 4.0 * float(params.frameDim.x) * float(params.frameDim.y) * normalizer / params.mutationCount;
    float3      p, dx, dy;
    for (uint channel = 0; channel < 3; ++channel)
    {
        p[channel]  = asfloat(splats[index + kPrimalChannel + channel]) * scale;
        dx[channel] = asfloat(splats[index + kGradientXChannel + channel]) * scale;
        dy[channel] = asfloat(splats[index + kGradientYChannel + channel]) * scale;
    }
    primal[id.xy]        = float4(p, 1.0);
    gradientX[id.xy]     = float4(dx, 1.0);
    gradientY[id.xy]     = float4(dy, 1.0);
    sampleDensity[id.xy] = float4(float3(asfloat(splats[index + kDensityChannel])), 1.0);
}
