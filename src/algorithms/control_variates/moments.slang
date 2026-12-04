#ifndef RENDERLAB_CONTROL_VARIATE_MOMENTS_SLANG
#define RENDERLAB_CONTROL_VARIATE_MOMENTS_SLANG

// Gradient mode: F = primal, H = horizontal difference, D = vertical difference.
// Re-render mode: F = edited, H = control, D = edited - control.
struct SampleMoments
{
    float3 meanF;
    float3 meanH;
    float3 meanD;
    float3 m2F;
    float3 m2H;
    float3 m2D;
};

void updateMoments(inout SampleMoments moments, float3 f, float3 h, float3 d, uint count)
{
    const float3 deltaF = f - moments.meanF;
    const float3 deltaH = h - moments.meanH;
    const float3 deltaD = d - moments.meanD;
    const float inverseCount = 1.0 / float(count);
    moments.meanF += deltaF * inverseCount;
    moments.meanH += deltaH * inverseCount;
    moments.meanD += deltaD * inverseCount;
    moments.m2F += deltaF * (f - moments.meanF);
    moments.m2H += deltaH * (h - moments.meanH);
    moments.m2D += deltaD * (d - moments.meanD);
}

#endif
