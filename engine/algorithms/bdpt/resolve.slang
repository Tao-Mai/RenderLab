Texture2D<float4> cameraRadiance;
StructuredBuffer<uint> splats;
[format("rgba32f")] RWTexture2D<float4> outputImage;

[shader("compute")]
[numthreads(8, 8, 1)]
void computeMain(uint3 dispatchId : SV_DispatchThreadID)
{
    uint2 frameDim;
    outputImage.GetDimensions(frameDim.x, frameDim.y);
    const uint2 pixel = dispatchId.xy;
    if (any(pixel >= frameDim))
        return;

    const uint index = 3u * (pixel.x + pixel.y * frameDim.x);
    const float3 lightRadiance = asfloat(uint3(splats[index], splats[index + 1u], splats[index + 2u]));
    // One light subpath per pixel: the splat sum already estimates pixel radiance.
    outputImage[pixel] = float4(cameraRadiance.Load(int3(pixel, 0)).rgb + lightRadiance, 1.0);
}
