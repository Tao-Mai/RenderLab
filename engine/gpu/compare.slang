#include "preview_color.slang"

static const uint kCompareModeSplit = 0;
static const uint kCompareModeDifference = 1;
static const uint kCompareModeError = 2;

static const float kSplitLineHalfWidth = 1.0f;
static const float kReferenceEpsilon = 1e-4f;
static const float3 kLuminanceWeights = float3(0.2126f, 0.7152f, 0.0722f);

// Polynomial approximation of the turbo colormap, by Anton Mikhailov.
float3 turboColormap(float value)
{
    const float x = saturate(value);
    const float4 kRed = float4(0.13572138f, 4.61539260f, -42.66032258f, 132.13108234f);
    const float4 kGreen = float4(0.09140261f, 2.19418839f, 4.84296658f, -14.18503333f);
    const float4 kBlue = float4(0.10667330f, 12.64194608f, -60.58204836f, 110.36276771f);
    const float2 kRed2 = float2(-152.94239396f, 59.28637943f);
    const float2 kGreen2 = float2(4.27729857f, 2.82956604f);
    const float2 kBlue2 = float2(-89.90310912f, 27.34824973f);

    const float4 powers = float4(1.0f, x, x * x, x * x * x);
    const float2 squares = powers.zw * powers.z;
    return saturate(float3(
        dot(powers, kRed) + dot(squares, kRed2),
        dot(powers, kGreen) + dot(squares, kGreen2),
        dot(powers, kBlue) + dot(squares, kBlue2)));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void main(
    uint3 threadId : SV_DispatchThreadID,
    uniform Texture2D<float4> candidateImage,
    uniform Texture2D<float4> referenceImage,
    uniform RWTexture2D<float4> outputImage,
    uniform uint mode,
    uniform float splitPosition,
    uniform float errorScale)
{
    uint width, height;
    outputImage.GetDimensions(width, height);
    const uint2 pixel = threadId.xy;
    if (pixel.x >= width || pixel.y >= height)
        return;

    const float3 candidate = candidateImage.Load(int3(pixel, 0)).rgb;
    const float3 reference = referenceImage.Load(int3(pixel, 0)).rgb;

    float3 color;
    if (mode == kCompareModeSplit)
    {
        const float splitColumn = splitPosition * float(width);
        const bool showReference = float(pixel.x) < splitColumn;
        color = toneMapPreview(showReference ? reference : candidate);
        if (abs(float(pixel.x) - splitColumn) < kSplitLineHalfWidth)
            color = float3(1.0f);
    }
    else if (mode == kCompareModeDifference)
    {
        color = toneMapPreview(abs(candidate - reference) * errorScale);
    }
    else
    {
        const float referenceLuminance = dot(reference, kLuminanceWeights);
        const float errorLuminance = dot(abs(candidate - reference), kLuminanceWeights);
        color = turboColormap(errorLuminance / max(referenceLuminance, kReferenceEpsilon) * errorScale);
    }

    outputImage[pixel] = float4(color, 1.0f);
}

