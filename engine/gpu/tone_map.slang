#include "preview_color.slang"

[shader("compute")]
[numthreads(8, 8, 1)]
void main(
    uint3 threadId : SV_DispatchThreadID,
    uniform Texture2D<float4> inputImage,
    uniform RWTexture2D<float4> outputImage
)
{
    uint width, height;
    outputImage.GetDimensions(width, height);
    uint2 pixel = threadId.xy;
    if (pixel.x >= width || pixel.y >= height)
        return;

    float4 color = inputImage.Load(int3(pixel, 0));
    outputImage[pixel] = float4(toneMapPreview(color.rgb), color.a);
}
