#include "splat_layout.slang"

struct ResolveParams
{
    uint2 frameDim;
    float mutationCount;
    float sampleWeight;
};

ConstantBuffer<ResolveParams> params;
StructuredBuffer<uint> splats;
[format("rgba32f")] RWTexture2D<float4> color;
[format("rgba32f")] RWTexture2D<float4> sampleDensity;

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= params.frameDim))
        return;

    const uint index = (id.x + id.y * params.frameDim.x) * kSplatChannels;
    // Raster positions are uniform over the entire image, so a pixel integral
    // needs the image-area Jacobian in addition to division by mutation count.
    const float scale = float(params.frameDim.x) * float(params.frameDim.y) / params.mutationCount;
    float3 radiance;
    for (uint channel = 0; channel < 3; ++channel)
        radiance[channel] = asfloat(splats[index + kRadianceChannel + channel]) * scale;

    const float density = asfloat(splats[index + kDensityChannel]);
    const float4 frameColor = float4(radiance, 1.0);
    const float4 frameDensity = float4(float3(density), 1.0);
    if (params.sampleWeight == 1.0)
    {
        color[id.xy] = frameColor;
        sampleDensity[id.xy] = frameDensity;
    }
    else
    {
        color[id.xy] = lerp(color[id.xy], frameColor, params.sampleWeight);
        sampleDensity[id.xy] = lerp(sampleDensity[id.xy], frameDensity, params.sampleWeight);
    }
}
