#include "path_reuse.slang"

RWStructuredBuffer<PathReuseSample> pathSamples;
RWStructuredBuffer<ReuseLightSample> lightSamples;
[format("rgba32f")] RWTexture2D<float4> localRadiance;

// First-hit emission is handled by the caller. Subsequent vertices use the
// existing light/BSDF MIS. Roulette depends only on this suffix, never its prefix.
float3 traceContinuation(RayDesc ray, HitInfo hit, uint firstDepth, inout SampleGenerator sg)
{
    EnvMapSampler environment = {};
    EmissiveUniformSampler emissive = {};
    float3 radiance = float3(0.0);
    float3 throughput = float3(1.0);
    ShadingData previousSd = {};
    BSDFProperties previousProps = {};
    float previousPdf = 0.0;
    const uint maxScatterDepth = uniforms.maxBounces + 1u;

    for (uint depth = firstDepth; depth <= maxScatterDepth; ++depth)
    {
        ShadingData sd = {};
        float3 emission = environment.eval(ray.Direction);
        if (hit.isValid())
        {
            sd = loadShadingData(hit, ray.Origin, ray.Direction);
            emission = gScene.materials.getMaterialInstance(sd).getProperties(sd).emission;
        }
        if (depth != firstDepth)
        {
            const float weight = evalEmissionMisWeight(environment, emissive, previousSd,
                previousProps.guideNormal, !previousProps.isTransmissive, ray, hit, sd, previousPdf);
            radiance += throughput * emission * weight;
        }
        if (!hit.isValid() || depth == maxScatterDepth)
            break;

        const StandardMaterialInstance mi = gScene.materials.getMaterialInstance(sd);
        radiance += throughput * evalDirectLighting(environment, emissive, sd, mi, true, sg);
        BSDFSample sample;
        if (!mi.sample(sd, sg, sample))
            break;

        throughput *= sampleWeight(sd, mi, sample, sg);
        if (!any(throughput > 0.0))
            break;
        if (depth >= kRussianRouletteStartBounce)
        {
            const float survival = saturate(max(throughput.x, max(throughput.y, throughput.z)));
            if (sampleNext1D(sg) >= survival)
                break;
            throughput /= survival;
        }

        previousSd = sd;
        previousProps = mi.getProperties(sd);
        previousPdf = sample.pdf;
        ray = makeScatterRay(sd, sample);
        hit = traceScatterRay(ray);
    }

    return radiance;
}

float hitLightPdf(const ShadingData previousSd, const StandardMaterialInstance previousMi,
    RayDesc ray, HitInfo hit)
{
    ShadingData sd = {};
    if (hit.isValid())
        sd = loadShadingData(hit, ray.Origin, ray.Direction);
    const BSDFProperties props = previousMi.getProperties(previousSd);

    return evalEmissionLightPdf(EnvMapSampler(), EmissiveUniformSampler(), previousSd,
        props.guideNormal, !props.isTransmissive, ray, hit, sd);
}

void generatePath(uint2 pixel, out PathReuseSample record, out float3 radiance)
{
    record = {};
    record.secondaryHit = makeInvalidHit().pack();
    radiance = float3(0.0);
    const uint pixelIndex = pixel.y * uniforms.frameDim.x + pixel.x;
    SampleGenerator sg = createPathSampleGenerator(pixel, uniforms.frameDim.x, uniforms.sampleIndex);
    const HitInfo primaryHit = HitInfo(vbuffer[pixel]);
    if (!primaryHit.isValid())
    {
        radiance = EnvMapSampler().eval(gScene.camera.computeRayPinhole(pixel, uniforms.frameDim).dir);

        return;
    }

    const ShadingData x = primaryShadingData(pixel, primaryHit);
    const StandardMaterialInstance xMaterial = gScene.materials.getMaterialInstance(x);
    radiance = xMaterial.getProperties(x).emission;
    radiance += evalDirectLighting(EnvMapSampler(), EmissiveUniformSampler(), x, xMaterial, true, sg);
    BSDFSample first;
    if (!xMaterial.sample(x, sg, first))
        return;

    const float3 prefixWeight = sampleWeight(x, xMaterial, first, sg);
    const RayDesc firstRay = makeScatterRay(x, first);
    const HitInfo secondaryHit = traceScatterRay(firstRay);
    const float firstLightPdf = hitLightPdf(x, xMaterial, firstRay, secondaryHit);
    const float emissionWeight = first.isLobe(LobeType::Delta) ? 1.0 : first.pdf / (first.pdf + firstLightPdf);
    radiance += prefixWeight * evalHitEmission(secondaryHit, firstRay) * emissionWeight;
    if (!secondaryHit.isValid() || uniforms.maxBounces == 0)
        return;

    // Delta x -> y is a distinct measure. Keep it local; the pixel still
    // receives continuous contributions from the other group members.
    if (first.isLobe(LobeType::Delta))
    {
        radiance += prefixWeight * traceContinuation(firstRay, secondaryHit, 1, sg);

        return;
    }

    record.secondaryHit = secondaryHit.pack();
    const ShadingData y = loadShadingData(secondaryHit, firstRay.Origin, firstRay.Direction);
    const StandardMaterialInstance yMaterial = gScene.materials.getMaterialInstance(y);
    const BSDFProperties yProps = yMaterial.getProperties(y);
    for (uint index = 0; index < uniforms.lightSampleCount; ++index)
    {
        ReuseLightSample saved = {};
        DirectLightSample light;
        // Uniform mesh selection, analytic selection and environment sampling
        // are independent of y's incoming direction. Do not reject by its BSDF.
        if (sampleDirectLight(EnvMapSampler(), EmissiveUniformSampler(), y, yProps, sg, light))
        {
            const float3 origin = computeRayOrigin(y.posW, dot(y.faceN, light.direction) >= 0.0 ? y.faceN : -y.faceN);
            if (traceShadowRay(origin, light.direction, light.distance))
            {
                saved.direction = light.direction;
                saved.pdf = light.pdf;
                saved.weightedRadiance = light.radiance / light.pdf;
                saved.bsdfMis = uint(light.bsdfMis);
            }
        }
        if (uniforms.groupSize == 1 && saved.pdf > 0.0)
        {
            const float bsdfPdf = saved.bsdfMis != 0 ? yMaterial.evalPdf(y, saved.direction) : 0.0;
            const float lightPdf = uniforms.lightSampleCount * saved.pdf;
            const float weight = lightPdf / (lightPdf + bsdfPdf);
            radiance += prefixWeight * yMaterial.eval(y, saved.direction, sg) * saved.weightedRadiance
                * (weight / float(uniforms.lightSampleCount));
        }
        if (uniforms.groupSize > 1)
            lightSamples[pixelIndex * uniforms.lightSampleCount + index] = saved;
    }

    BSDFSample second;
    if (!yMaterial.sample(y, sg, second))
        return;

    const RayDesc secondRay = makeScatterRay(y, second);
    const HitInfo nextHit = traceScatterRay(secondRay);
    const float3 emission = evalHitEmission(nextHit, secondRay);
    const float3 continuation = traceContinuation(secondRay, nextHit, 2, sg);
    if (second.isLobe(LobeType::Delta))
    {
        radiance += prefixWeight * second.weight * (emission + continuation);

        return;
    }

    record.hasScatter = 1;
    record.scatterDirection = second.wo;
    record.emission = emission;
    record.emissionLightPdf = hitLightPdf(y, yMaterial, secondRay, nextHit);
    record.continuation = continuation;
    if (uniforms.groupSize == 1)
    {
        const float weight = second.pdf / (second.pdf + uniforms.lightSampleCount * record.emissionLightPdf);
        radiance += prefixWeight * sampleWeight(y, yMaterial, second, sg) * (continuation + emission * weight);
    }
}

[shader("compute")]
[numthreads(kThreadsPerAxis, kThreadsPerAxis, 1)]
void computeMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchThreadId.xy;
    if (any(pixel >= uniforms.frameDim))
        return;

    PathReuseSample sample;
    float3 radiance;
    generatePath(pixel, sample, radiance);
    if (uniforms.groupSize > 1)
        pathSamples[pixel.y * uniforms.frameDim.x + pixel.x] = sample;
    localRadiance[pixel] = float4(radiance, 1.0);
}
