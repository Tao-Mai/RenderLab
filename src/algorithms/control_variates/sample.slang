#include "moments.slang"
#include "tracing.slang"

struct SampleParams
{
    uint2 frameDim;
    uint  maxBounces;
    uint  sampleIndex;
    uint  sampleCount;
    uint  seed;
    uint  mode;
};

ConstantBuffer<SampleParams>      params;
ParameterBlock<MaterialSystem>    controlMaterials;
RWStructuredBuffer<SampleMoments> moments;

static const uint kGradientMode    = 0;
static const uint kReRenderingMode = 2;

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    const uint2 pixel = id.xy;
    if (any(pixel >= params.frameDim))
        return;

    const uint pixelIndex = pixel.x + pixel.y * params.frameDim.x;
    for (uint sampleOffset = 0; sampleOffset < params.sampleCount; ++sampleOffset)
    {
        const uint      currentIndex = params.sampleIndex + sampleOffset;
        SampleGenerator state        = SampleGenerator(pixelIndex, params.seed + currentIndex);
        const float2    raster       = float2(pixel) + sampleNext2D(state);
        const RayDesc   ray          = gScene.camera.computeRayPinhole(raster, params.frameDim).toRayDesc();
        const float3    f            = traceControlVariatePath(ray, gScene.materials, params.maxBounces, state);
        float3          h            = float3(0.0);
        float3          d            = float3(0.0);

        if (params.mode == kGradientMode)
        {
            if (pixel.x + 1u < params.frameDim.x)
            {
                const RayDesc shifted = gScene.camera.computeRayPinhole(raster + float2(1.0, 0.0), params.frameDim).toRayDesc();
                h = traceControlVariatePath(shifted, gScene.materials, params.maxBounces, state) - f;
            }
            if (pixel.y + 1u < params.frameDim.y)
            {
                const RayDesc shifted = gScene.camera.computeRayPinhole(raster + float2(0.0, 1.0), params.frameDim).toRayDesc();
                d = traceControlVariatePath(shifted, gScene.materials, params.maxBounces, state) - f;
            }
        }
        else if (params.mode == kReRenderingMode)
        {
            h = traceControlVariatePath(ray, controlMaterials, params.maxBounces, state);
            d = f - h;
        }

        const uint    half  = currentIndex & 1u;
        const uint    count = currentIndex / 2u + 1u;
        const uint    index = pixelIndex * 2u + half;
        SampleMoments value = count == 1u ? SampleMoments() : moments[index];
        updateMoments(value, f, h, d, count);
        moments[index] = value;
    }
}
