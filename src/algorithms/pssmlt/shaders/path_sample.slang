#ifndef RENDERLAB_PSSMLT_PATH_SAMPLE_SLANG
#define RENDERLAB_PSSMLT_PATH_SAMPLE_SLANG

#include "primary_samples.slang"
#include "Rendering/Lights/EmissiveUniformSampler.slang"
#include "algorithms/shared/shaders/path_tracing_inline.slang"
#include "algorithms/shared/shaders/path_tracer_lighting.slang"
#include "Utils/Color/ColorHelpers.slang"

struct PssMltSample
{
    float3 radiance;
    float target;
    uint pixel;
};

// S(u) is an ordinary camera path tracer with NEE/BSDF balance MIS. All random
// decisions, including the image position and roulette, belong to the primary
// vector. This estimator already includes the path-sampling Jacobian F*(u).
PssMltSample evaluatePath(inout PrimarySampler sampler)
{
    const float2 raster = sampleNext2D(sampler) * float2(uniforms.frameDim);
    const uint2 pixel = uint2(raster);
    PssMltSample result = {};
    result.pixel = pixel.x + pixel.y * uniforms.frameDim.x;

    RayDesc ray = gScene.camera.computeRayPinhole(raster, uniforms.frameDim).toRayDesc();
    HitInfo hit = traceScatterRay(ray);
    float3 throughput = float3(1.0);
    ShadingData previousSd = {};
    float3 previousNormal = float3(0.0);
    bool previousUpper = true;
    float previousBsdfPdf = 0.0;

    // Match MinimalPathTracer: maxBounces counts indirect bounces, so even zero
    // permits direct NEE and one BSDF sample from the primary surface.
    const uint scatterCount = uniforms.maxBounces + 1u;
    for (uint bounce = 0; bounce <= scatterCount; ++bounce)
    {
        if (!hit.isValid())
        {
            const float emissionWeight = bounce == 0 ? 1.0
                : evalEmissionMisWeight(EnvMapSampler(), EmissiveUniformSampler(), previousSd,
                    previousNormal, previousUpper, ray, hit, ShadingData(), previousBsdfPdf);
            result.radiance += throughput * EnvMapSampler().eval(ray.Direction) * emissionWeight;
            break;
        }

        const ShadingData sd = loadShadingData(hit, ray.Origin, ray.Direction);
        const StandardMaterialInstance material = gScene.materials.getMaterialInstance(sd);
        const BSDFProperties props = material.getProperties(sd);
        const float emissionWeight = bounce == 0 ? 1.0
            : evalEmissionMisWeight(EnvMapSampler(), EmissiveUniformSampler(), previousSd,
                previousNormal, previousUpper, ray, hit, sd, previousBsdfPdf);
        result.radiance += throughput * props.emission * emissionWeight;
        if (bounce == scatterCount)
            break;

        // A branch in one sampler cannot change another sampler's coordinates.
        const uint bounceDimension = kCameraDimensions + bounce * kDimensionsPerBounce;
        sampler.dimension = bounceDimension;
        result.radiance += throughput * evalDirectLighting(EnvMapSampler(), EmissiveUniformSampler(), sd, material, true, sampler);

        sampler.dimension = bounceDimension + kBsdfDimensionOffset;
        BSDFSample sampled;
        if (!material.sample(sd, sampler, sampled) || !any(sampled.weight > 0.0))
            break;

        throughput *= sampled.weight;
        if (uniforms.useRussianRoulette != 0 && bounce >= kRussianRouletteStartBounce)
        {
            sampler.dimension = bounceDimension + kRouletteDimensionOffset;
            const float survival = saturate(max(throughput.x, max(throughput.y, throughput.z)));
            if (survival == 0.0 || sampleNext1D(sampler) >= survival)
                break;

            throughput /= survival;
        }

        previousSd = sd;
        previousNormal = props.guideNormal;
        previousUpper = !props.isTransmissive;
        previousBsdfPdf = sampled.isLobe(LobeType::Delta) ? 0.0 : sampled.pdf;
        ray = makeScatterRay(sd, sampled);
        hit = traceScatterRay(ray);
    }
    result.target = luminance(result.radiance);

    return result;
}

#endif
