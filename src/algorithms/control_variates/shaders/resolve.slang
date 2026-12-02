struct ResolveParams
{
    uint2 frameDim;
    uint  halfIndex;
    uint  crossWeight;
};

ConstantBuffer<ResolveParams>           params;
Texture2D<float4>                       inputImage;
[format("rgba32f")] RWTexture2D<float4> resultImage;

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    const uint2 pixel = id.xy;
    if (any(pixel >= params.frameDim))
        return;

    const float3 value = inputImage[pixel].rgb;
    if (params.crossWeight == 0u)
        resultImage[pixel] = float4(value, 1.0);
    else if (params.halfIndex == 0u)
        resultImage[pixel] = float4(0.5 * value, 1.0);
    else
        resultImage[pixel] = float4(resultImage[pixel].rgb + 0.5 * value, 1.0);
}
