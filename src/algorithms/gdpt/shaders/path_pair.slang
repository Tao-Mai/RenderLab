#ifndef RENDERLAB_GDPT_PATH_PAIR_SLANG
#define RENDERLAB_GDPT_PATH_PAIR_SLANG

#include "sample_layout.slang"
#include "path_shift.slang"
#include "Rendering/Lights/EmissiveUniformSampler.slang"
#include "algorithms/shared/shaders/path_tracer_lighting.slang"

static const uint kGdptNeighborCount = 4;
static const int2 kGdptNeighborOffsets[kGdptNeighborCount] = {
    int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)
};

struct GdptContribution
{
    float3 estimate;
    float sampledPdf;
    float combinedPdf;
};

struct GdptOffsetPath
{
    RayDesc ray;
    HitInfo hit;
    float3 throughput;
    float logDensityRatio;  // log(p_offset * J / p_base) for preceding scattering events.
    bool active;
    bool connected;
};

struct GdptShiftStep
{
    RayDesc ray;
    HitInfo hit;
    GdptScatter scatter;
    float logJacobian;
    bool mapped;
    bool connected;
};

struct GdptBaseStep
{
    RayDesc ray;
    HitInfo hit;
    GdptVertex endpoint;
    GdptScatter scatter;
    bool delta;
    bool transmission;
};

float3 evaluateGdptGradient(GdptContribution base, GdptContribution offset, float logRatio, bool jointEmitterMis)
{
    const float basePdf = jointEmitterMis ? base.combinedPdf : base.sampledPdf;
    const float offsetPdf = jointEmitterMis ? offset.combinedPdf : offset.sampledPdf;
    if (offsetPdf == 0.0)
        return -base.estimate;

    // Eq. 10 expressed using normalized estimates on each side. Evaluate both
    // weights without exponentiating a large positive log density ratio.
    const float logOdds = logRatio + log(offsetPdf) - log(basePdf);
    const float ratio = exp(-abs(logOdds));
    const float baseWeight = logOdds > 0.0 ? ratio : 1.0;
    const float offsetWeight = logOdds > 0.0 ? 1.0 : ratio;

    return (offsetWeight * offset.estimate - baseWeight * base.estimate) / (1.0 + ratio);
}

GdptContribution sampleGdptDirect(GdptVertex vertex, float3 throughput, inout SampleGenerator sampler,
    out DirectLightSample light)
{
    GdptContribution contribution = {};
    if (!sampleDirectLight(EnvMapSampler(), EmissiveUniformSampler(), vertex.sd, vertex.properties, sampler, light))
        return contribution;

    const RayDesc ray = makeGdptRay(vertex.sd, light.direction);
    if (!traceShadowRay(ray.Origin, ray.Direction, light.distance))
        return contribution;

    const float bsdfPdf = light.bsdfMis ? vertex.material.evalPdf(vertex.sd, light.direction) : 0.0;
    const float3 scattering = vertex.material.eval(vertex.sd, light.direction, sampler);
    contribution.sampledPdf = light.pdf;
    contribution.combinedPdf = light.pdf + bsdfPdf;
    contribution.estimate = throughput * scattering * light.radiance / contribution.combinedPdf;

    return contribution;
}

float3 shiftGdptDirect(GdptContribution baseDirect, DirectLightSample baseLight, GdptVertex base,
    GdptVertex offset, GdptOffsetPath path, SampleGenerator sampler)
{
    if (baseDirect.sampledPdf == 0.0)
        return float3(0.0);

    // Identical emitter coordinates are sampled at each offset shading point.
    DirectLightSample offsetLight;
    const GdptContribution offsetDirect = sampleGdptDirect(offset, path.throughput, sampler, offsetLight);
    if (offsetDirect.sampledPdf == 0.0)
        return -baseDirect.estimate;

    // Emissive triangles and the environment use solid-angle PDFs. Their ratio
    // is the Jacobian of holding the sampled emitter point or direction fixed.
    const float logJacobian = baseLight.bsdfMis ? log(baseLight.pdf) - log(offsetLight.pdf) : 0.0;

    return evaluateGdptGradient(baseDirect, offsetDirect, path.logDensityRatio + logJacobian,
        base.diffuse || path.connected);
}

GdptContribution evaluateGdptEmission(GdptVertex from, float3 throughput, GdptScatter scatter, bool delta,
    RayDesc ray, HitInfo hit, GdptVertex endpoint)
{
    const float lightPdf = delta ? 0.0 : evalEmissionLightPdf(EnvMapSampler(), EmissiveUniformSampler(),
        from.sd, from.properties.guideNormal, !from.properties.isTransmissive, ray, hit, endpoint.sd);
    GdptContribution contribution = {};
    contribution.sampledPdf = scatter.pdf;
    contribution.combinedPdf = scatter.pdf + lightPdf;
    if (contribution.combinedPdf == 0.0)
        return contribution;

    const float3 emission = hit.isValid() ? endpoint.properties.emission : EnvMapSampler().eval(ray.Direction);
    contribution.estimate = throughput * scatter.numerator * emission / contribution.combinedPdf;

    return contribution;
}

GdptBaseStep sampleGdptScatter(GdptVertex base, float roughnessThreshold, inout SampleGenerator sampler)
{
    GdptBaseStep step = {};
    BSDFSample sampled;
    if (!base.material.sample(base.sd, sampler, sampled))
        return step;

    step.delta = sampled.isLobe(LobeType::Delta);
    step.transmission = sampled.isLobe(LobeType::Transmission);
    if (step.delta)
    {
        step.scatter = evaluateGdptDelta(base, step.transmission);
    }
    else
    {
        // The sampler reports the mixture PDF and a weight for the selected
        // lobe. Gradient MIS uses the marginal BSDF evaluation instead.
        step.scatter.numerator = base.material.eval(base.sd, sampled.wo, sampler);
        step.scatter.pdf = sampled.pdf;
    }
    if (step.scatter.pdf == 0.0)
        return step;

    step.scatter.direction = sampled.wo;
    step.ray = makeGdptRay(base.sd, sampled.wo);
    step.hit = traceScatterRay(step.ray);
    if (step.hit.isValid())
        step.endpoint = loadGdptVertex(step.hit, step.ray, roughnessThreshold);

    return step;
}

GdptShiftStep shiftGdptScatter(GdptVertex base, GdptVertex offset, GdptBaseStep baseStep, bool alreadyConnected, bool reconnect,
    inout SampleGenerator sampler)
{
    GdptShiftStep step = {};
    if (alreadyConnected && all(base.sd.V == offset.sd.V))
    {
        step.ray = baseStep.ray;
        step.hit = baseStep.hit;
        step.scatter = baseStep.scatter;
        step.mapped = true;
        step.connected = true;

        return step;
    }

    if (reconnect)
    {
        step.ray = baseStep.ray;
        if (!alreadyConnected
            && !reconnectGdptPath(base, offset, baseStep.ray, baseStep.hit, baseStep.endpoint.sd, step.ray, step.logJacobian))
            return step;

        step.hit = baseStep.hit;
        step.scatter = evaluateGdptScatter(offset, step.ray.Direction, sampler);
        step.mapped = true;
        step.connected = true;

        return step;
    }

    if (baseStep.delta)
    {
        step.scatter = evaluateGdptDelta(offset, baseStep.transmission);
    }
    else
    {
        float3 direction;
        if (!shiftGdptHalfVector(base, offset, baseStep.scatter.direction, direction, step.logJacobian))
            return step;

        step.scatter = evaluateGdptScatter(offset, direction, sampler);
    }

    if (step.scatter.pdf > 0.0)
    {
        step.ray = makeGdptRay(offset.sd, step.scatter.direction);
        step.hit = traceScatterRay(step.ray);
        step.mapped = true;
    }

    return step;
}

float3 shiftGdptEmission(GdptContribution baseEmission, GdptVertex base, GdptVertex offset, GdptBaseStep baseStep,
    float roughnessThreshold, bool continues, SampleGenerator sampler, inout GdptOffsetPath path)
{
    // Diffuse BSDF and emitter samples reconnect to the same endpoint. At a
    // glossy surface the two mappings differ, so emitter MIS stays local.
    const bool reconnectEmitter = !baseStep.delta && (path.connected || base.diffuse);
    GdptShiftStep step = shiftGdptScatter(base, offset, baseStep, path.connected, reconnectEmitter, sampler);
    GdptVertex offsetNext = {};
    if (step.mapped && step.hit.isValid())
        offsetNext = loadGdptVertex(step.hit, step.ray, roughnessThreshold);

    bool symmetric = step.mapped && baseStep.hit.isValid() == step.hit.isValid();
    if (symmetric && baseStep.hit.isValid())
        symmetric = reconnectEmitter ? baseStep.endpoint.sd.frontFacing == offsetNext.sd.frontFacing
            : baseStep.endpoint.diffuse == offsetNext.diffuse;

    float3 gradient = -baseEmission.estimate;
    if (symmetric)
    {
        const GdptContribution offsetEmission = evaluateGdptEmission(offset, path.throughput,
            step.scatter, baseStep.delta, step.ray, step.hit, offsetNext);
        gradient = evaluateGdptGradient(baseEmission, offsetEmission, path.logDensityRatio + step.logJacobian,
            reconnectEmitter);
    }

    if (continues)
    {
        const bool reconnectContinuation = !baseStep.delta && (path.connected || (base.diffuse && baseStep.endpoint.diffuse));
        if (reconnectContinuation != reconnectEmitter)
        {
            step = shiftGdptScatter(base, offset, baseStep, path.connected, reconnectContinuation, sampler);
            if (step.mapped && step.hit.isValid())
                offsetNext = loadGdptVertex(step.hit, step.ray, roughnessThreshold);
        }

        path.active = step.mapped && step.hit.isValid() && step.scatter.pdf > 0.0 && baseStep.endpoint.diffuse == offsetNext.diffuse;
        if (path.active)
        {
            path.ray = step.ray;
            path.hit = step.hit;
            path.throughput *= step.scatter.numerator / step.scatter.pdf;
            path.logDensityRatio += step.logJacobian + log(step.scatter.pdf) - log(baseStep.scatter.pdf);
            path.connected = step.connected;
        }
    }

    return gradient;
}

GradientPathSample traceGradientPath(float2 raster, uint2 frameDim, uint maxBounces, float roughnessThreshold,
    inout SampleGenerator sampler)
{
    GradientPathSample result = {};
    const RayDesc primaryRay = gScene.camera.computeRayPinhole(raster, frameDim).toRayDesc();
    const HitInfo primaryHit = traceScatterRay(primaryRay);
    if (!primaryHit.isValid())
    {
        result.direct = EnvMapSampler().eval(primaryRay.Direction);

        return result;
    }

    GdptVertex base = loadGdptVertex(primaryHit, primaryRay, roughnessThreshold);
    result.direct = base.properties.emission;

    const int2 pixel = int2(raster);
    GdptOffsetPath offsets[kGdptNeighborCount];
    float3 gradients[kGdptNeighborCount];
    for (uint i = 0; i < kGdptNeighborCount; ++i)
    {
        offsets[i] = GdptOffsetPath();
        gradients[i] = float3(0.0);
        const int2 neighbor = pixel + kGdptNeighborOffsets[i];
        if (any(neighbor < 0) || any(neighbor >= int2(frameDim)))
            continue;

        const RayDesc ray = gScene.camera.computeRayPinhole(raster + float2(kGdptNeighborOffsets[i]), frameDim).toRayDesc();
        const HitInfo hit = traceScatterRay(ray);
        offsets[i].ray = ray;
        offsets[i].hit = hit;
        offsets[i].throughput = float3(1.0);
        if (hit.isValid())
            offsets[i].active = loadGdptVertex(hit, ray, roughnessThreshold).diffuse == base.diffuse;
    }

    const uint maxScatterBounces = maxBounces + 1u;
    float3 throughput = float3(1.0);
    for (uint bounce = 0; bounce < maxScatterBounces; ++bounce)
    {
        const SampleGenerator lightSampler = sampler;
        DirectLightSample baseLight;
        const GdptContribution baseDirect = sampleGdptDirect(base, throughput, sampler, baseLight);
        const GdptBaseStep baseStep = sampleGdptScatter(base, roughnessThreshold, sampler);
        const bool scattered = baseStep.scatter.pdf > 0.0;
        const bool continues = scattered && baseStep.hit.isValid() && bounce + 1u < maxScatterBounces;
        GdptContribution baseEmission = {};
        if (scattered)
            baseEmission = evaluateGdptEmission(base, throughput, baseStep.scatter, baseStep.delta,
                baseStep.ray, baseStep.hit, baseStep.endpoint);

        result.primal += baseDirect.estimate + baseEmission.estimate;

        for (uint i = 0; i < kGdptNeighborCount; ++i)
        {
            GdptOffsetPath path = offsets[i];
            if (!path.active)
            {
                gradients[i] -= baseDirect.estimate + baseEmission.estimate;
                continue;
            }

            const GdptVertex offset = loadGdptVertex(path.hit, path.ray, roughnessThreshold);
            gradients[i] += shiftGdptDirect(baseDirect, baseLight, base, offset, path, lightSampler);
            if (scattered)
                gradients[i] += shiftGdptEmission(baseEmission, base, offset, baseStep,
                    roughnessThreshold, continues, sampler, path);
            offsets[i] = path;
        }

        if (!continues)
            break;

        throughput *= baseStep.scatter.numerator / baseStep.scatter.pdf;
        base = baseStep.endpoint;
    }

    result.left = pixel.x > 0 ? gradients[0] : float3(0.0);
    result.right = pixel.x + 1 < int(frameDim.x) ? gradients[1] : float3(0.0);
    result.up = pixel.y > 0 ? gradients[2] : float3(0.0);
    result.down = pixel.y + 1 < int(frameDim.y) ? gradients[3] : float3(0.0);

    return result;
}

#endif
