#include "path_pair.slang"

struct SampleParams
{
    uint2 frameDim;
    uint  maxBounces;
    uint  sampleIndex;
    uint  sampleCount;
    float roughnessThreshold;
};

ConstantBuffer<SampleParams>           params;
RWStructuredBuffer<GradientPathSample> pathSamples;

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    const uint2 pixel = id.xy;
    if (any(pixel >= params.frameDim))
        return;

    const uint         pixelIndex = pixel.x + pixel.y * params.frameDim.x;
    GradientPathSample batch      = {};
    for (uint sampleOffset = 0; sampleOffset < params.sampleCount; ++sampleOffset)
    {
        SampleGenerator sampler  = SampleGenerator(pixelIndex, params.sampleIndex + sampleOffset);
        const float2    raster   = float2(pixel) + sampleNext2D(sampler);
        const GradientPathSample sample =
            traceGradientPath(raster, params.frameDim, params.maxBounces, params.roughnessThreshold, sampler);

        batch.primal += sample.primal;
        batch.direct += sample.direct;
        batch.left   += sample.left;
        batch.right  += sample.right;
        batch.up     += sample.up;
        batch.down   += sample.down;
    }

    pathSamples[pixelIndex] = batch;
}
