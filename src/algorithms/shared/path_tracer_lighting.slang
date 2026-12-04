#ifndef RENDERLAB_PATH_TRACER_LIGHTING_SLANG
#define RENDERLAB_PATH_TRACER_LIGHTING_SLANG

#include "Rendering/Lights/EmissiveLightSamplerInterface.slang"
#include "Rendering/Lights/EnvMapSampler.slang"
#include "Rendering/Lights/LightHelpers.slang"
#include "path_tracing.slang"

uint getLightSamplingGroupCount()
{
    return uint(USE_ANALYTIC_LIGHTS != 0 && gScene.getLightCount() > 0)
        + uint(USE_EMISSIVE_LIGHTS != 0 && !gScene.lightCollection.isEmpty()) + uint(HAS_ENV);
}

struct DirectLightSample
{
    float3 direction;
    float distance;
    float3 radiance;
    float pdf;
    bool bsdfMis;  // Whether this emitter can also be hit by BSDF sampling.
};

bool sampleDirectLight<EmissiveSampler : IEmissiveLightSampler, S : ISampleGenerator>(
    EnvMapSampler envMapSampler, EmissiveSampler emissiveSampler,
    const ShadingData sd, const BSDFProperties props, inout S state, out DirectLightSample result)
{
    result = {};
    const uint groupCount = getLightSamplingGroupCount();
    if (groupCount == 0)
        return false;

    const uint analyticCount = gScene.getLightCount();
    const uint analyticGroups = uint(USE_ANALYTIC_LIGHTS != 0 && analyticCount > 0);
    const uint emissiveGroups = uint(USE_EMISSIVE_LIGHTS != 0 && !gScene.lightCollection.isEmpty());
    const uint group = min(uint(sampleNext1D(state) * groupCount), groupCount - 1u);
    const float groupPdf = 1.0 / float(groupCount);
    const bool upperHemisphere = !props.isTransmissive;

    float3 direction;
    float distance;
    float3 radiance;
    float lightPdf;
    bool useBrdfMis = true;

    if (group < analyticGroups)
    {
        const uint lightIndex = min(uint(sampleNext1D(state) * analyticCount), analyticCount - 1u);

        AnalyticLightSample sample;
        if (!sampleLight(sd.posW, gScene.getLight(lightIndex), state, sample))
            return false;

        direction = sample.dir;
        distance = sample.distance;
        // AnalyticLightSample.Li is already divided by the within-light sampling PDF.
        lightPdf = groupPdf / float(analyticCount);
        radiance = sample.Li;

        // Analytic lights have no geometry for a competing BRDF hit.
        useBrdfMis = false;
    }
    else if (group < analyticGroups + emissiveGroups)
    {
        TriangleLightSample sample = {};
        if (!emissiveSampler.sampleLight(sd.posW, props.guideNormal, upperHemisphere, state, sample))
            return false;

        direction = sample.dir;
        distance = sample.distance;
        lightPdf = groupPdf * sample.pdf;
        radiance = sample.Le;
    }
    else
    {
        EnvMapSample sample;
        if (!envMapSampler.sample(sampleNext2D(state), sample))
            return false;

        direction = sample.dir;
        distance = kMaxLightDistance;
        lightPdf = groupPdf * sample.pdf;
        radiance = sample.Le;
    }

    result.direction = direction;
    result.distance = distance;
    result.radiance = radiance;
    result.pdf = lightPdf;
    result.bsdfMis = useBrdfMis;

    return true;
}

float3 evalDirectLighting<EmissiveSampler : IEmissiveLightSampler, MaterialInstance : IMaterialInstance, S : ISampleGenerator>(
    EnvMapSampler envMapSampler, EmissiveSampler emissiveSampler,
    const ShadingData sd, const MaterialInstance mi, bool useMis, inout S state)
{
    DirectLightSample sample;
    if (!sampleDirectLight(envMapSampler, emissiveSampler, sd, mi.getProperties(sd), state, sample))
        return float3(0.0);

    const float brdfPdf = useMis && sample.bsdfMis ? mi.evalPdf(sd, sample.direction) : 0.0;
    const float weight = sample.pdf / (sample.pdf + brdfPdf);
    const float3 contribution = mi.eval(sd, sample.direction, state) * sample.radiance * (weight / sample.pdf);
    const float3 shadowOrigin = computeRayOrigin(sd.posW, dot(sd.faceN, sample.direction) >= 0.f ? sd.faceN : -sd.faceN);
    if (!any(contribution > 0.0) || !traceShadowRay(shadowOrigin, sample.direction, sample.distance))
        return float3(0.0);

    return contribution;
}

float evalEmissionLightPdf<EmissiveSampler : IEmissiveLightSampler>(
    EnvMapSampler envMapSampler, EmissiveSampler emissiveSampler,
    const ShadingData previousSd, const float3 previousNormal, const bool upperHemisphere,
    RayDesc ray, const HitInfo hit, const ShadingData hitSd)
{
    float lightPdf;
    if (hit.isValid())
    {
        if (USE_EMISSIVE_LIGHTS == 0 || gScene.lightCollection.isEmpty() || hit.getType() != HitType::Triangle)
            return 0.0;

        const TriangleHit triangleHit = hit.getTriangleHit();
        const uint triIdx = gScene.lightCollection.getTriangleIndex(triangleHit.instanceID, triangleHit.primitiveIndex);
        if (triIdx == LightCollection::kInvalidIndex)
            return 0.0;

        const TriangleLightHit lightHit = { triIdx, hitSd.posW, hitSd.faceN };
        lightPdf = emissiveSampler.evalPdf(previousSd.posW, previousNormal, upperHemisphere, lightHit);
    }
    else
    {
#if HAS_ENV
        lightPdf = envMapSampler.evalPdf(ray.Direction);
#else
        return 0.0;
#endif
    }

    return lightPdf / float(getLightSamplingGroupCount());
}

float evalEmissionMisWeight<EmissiveSampler : IEmissiveLightSampler>(
    EnvMapSampler envMapSampler, EmissiveSampler emissiveSampler,
    const ShadingData previousSd, const float3 previousNormal, const bool upperHemisphere,
    RayDesc ray, const HitInfo hit, const ShadingData hitSd, float brdfPdf)
{
    if (brdfPdf == 0.0)
        return 1.0;

    const float lightPdf = evalEmissionLightPdf(
        envMapSampler, emissiveSampler, previousSd, previousNormal, upperHemisphere, ray, hit, hitSd);

    return brdfPdf / (brdfPdf + lightPdf);
}

#endif
