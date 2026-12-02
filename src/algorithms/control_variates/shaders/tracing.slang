#ifndef RENDERLAB_CONTROL_VARIATE_TRACING_SLANG
#define RENDERLAB_CONTROL_VARIATE_TRACING_SLANG

#include "Rendering/Lights/EmissiveUniformSampler.slang"
#include "algorithms/shared/shaders/path_tracing_inline.slang"
#include "algorithms/shared/shaders/path_tracer_lighting.slang"

// Replay identical primary samples for the paired estimator. Each path retains
// its own BSDF PDF and roulette, including delta lobes and changed support.
float3 traceControlVariatePath(
    RayDesc ray, MaterialSystem materials, uint maxBounces, SampleGenerator state
)
{
    EnvMapSampler          environment       = {};
    EmissiveUniformSampler emissive          = {};
    float3                 radiance          = float3(0.0);
    float3                 throughput        = float3(1.0);
    ShadingData            previousSd        = {};
    BSDFProperties         previousProps     = {};
    float                  previousPdf       = 0.0;
    const uint             maxScatterBounces = maxBounces + 1u;
    HitInfo                hit               = traceScatterRay(ray);

    for (uint bounce = 0; bounce <= maxScatterBounces; ++bounce)
    {
        ShadingData sd       = {};
        float3      emission = environment.eval(ray.Direction);
        if (hit.isValid())
        {
            // ShadingData stores geometry only; material setup uses the chosen table.
            sd       = loadShadingData(hit, ray.Origin, ray.Direction);
            emission = materials.getMaterialInstance(sd).getProperties(sd).emission;
        }

        const float emissionWeight = bounce == 0 ? 1.0 : evalEmissionMisWeight(
            environment, emissive, previousSd, previousProps.guideNormal, !previousProps.isTransmissive,
            ray, hit, sd, previousPdf);
        radiance += throughput * emission * emissionWeight;
        if (!hit.isValid() || bounce == maxScatterBounces)
            break;

        const StandardMaterialInstance material   = materials.getMaterialInstance(sd);
        const BSDFProperties           properties = material.getProperties(sd);
        radiance += throughput * evalDirectLighting(environment, emissive, sd, material, true, state);

        BSDFSample sampled;
        if (!material.sample(sd, state, sampled) || !any(sampled.weight > 0.0))
            break;
        throughput *= sampled.weight;

        if (bounce >= kRussianRouletteStartBounce)
        {
            const float survival = saturate(max(throughput.x, max(throughput.y, throughput.z)));
            if (survival == 0.0 || sampleNext1D(state) >= survival)
                break;
            throughput /= survival;
        }

        ray           = makeScatterRay(sd, sampled);
        previousSd    = sd;
        previousProps = properties;
        previousPdf   = sampled.isLobe(LobeType::Delta) ? 0.0 : sampled.pdf;
        hit           = traceScatterRay(ray);
    }

    return radiance;
}

#endif
