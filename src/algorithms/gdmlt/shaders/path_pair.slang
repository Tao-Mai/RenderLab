#ifndef RENDERLAB_GDMLT_PATH_PAIR_SLANG
#define RENDERLAB_GDMLT_PATH_PAIR_SLANG

#include "primary_samples.slang"
#include "Rendering/Lights/EmissiveUniformSampler.slang"
#include "algorithms/shared/shaders/path_tracing_inline.slang"
#include "algorithms/shared/shaders/path_tracer_lighting.slang"
#include "Utils/Color/ColorHelpers.slang"

struct ExtendedPathSample
{
    float3 primal;
    float target;
    float3 gradient;
    uint pixel;
    uint gradientPixel;
    uint axis;
};

// In raster/solid-angle coordinates the camera-area Jacobian of paper section
// 5.2 cancels the camera importance ratio. The remaining factor is G(xt,y)/G(x,y).
// Keeping it is essential: treating this reconnection as a unit-Jacobian replay
// creates the artifact illustrated in paper figure 4.
bool reconnect(const ShadingData base, const ShadingData shifted, const ShadingData next,
    out RayDesc ray, out float geometryRatio)
{
    const float3 baseSegment = next.posW - base.posW;
    const float3 shiftedSegment = next.posW - shifted.posW;
    const float baseDistanceSquared = dot(baseSegment, baseSegment);
    const float shiftedDistanceSquared = dot(shiftedSegment, shiftedSegment);
    ray = {};
    geometryRatio = 0.0;
    if (shiftedDistanceSquared == 0.0)
        return false;

    ray.Direction = shiftedSegment * rsqrt(shiftedDistanceSquared);
    const float baseGeometry = abs(dot(next.faceN, normalize(baseSegment))) / baseDistanceSquared;
    const float shiftedGeometry = abs(dot(next.faceN, ray.Direction)) / shiftedDistanceSquared;
    if (baseGeometry == 0.0 || shiftedGeometry == 0.0)
        return false;

    geometryRatio = shiftedGeometry / baseGeometry;
    ray.Origin = computeRayOrigin(shifted.posW, dot(shifted.faceN, ray.Direction) >= 0.0 ? shifted.faceN : -shifted.faceN);
    const float3 end = computeRayOrigin(next.posW, dot(next.faceN, -ray.Direction) >= 0.0 ? next.faceN : -next.faceN);
    const float3 segment = end - ray.Origin;
    if (dot(segment, ray.Direction) <= 0.0)
        return false;

    return traceShadowRay(ray.Origin, normalize(segment), length(segment));
}

float3 directLighting(const ShadingData sd, inout PrimarySampler sampler)
{
    const StandardMaterialInstance material = gScene.materials.getMaterialInstance(sd);
    DirectLightSample light;
    if (!sampleDirectLight(EnvMapSampler(), EmissiveUniformSampler(), sd, material.getProperties(sd), sampler, light))
        return float3(0.0);

    const float bsdfPdf = light.bsdfMis ? material.evalPdf(sd, light.direction) : 0.0;
    const float3 value = material.eval(sd, light.direction, sampler) * light.radiance / (light.pdf + bsdfPdf);
    const float3 origin = computeRayOrigin(sd.posW, dot(sd.faceN, light.direction) >= 0.0 ? sd.faceN : -sd.faceN);
    if (!any(value > 0.0) || !traceShadowRay(origin, light.direction, light.distance))
        return float3(0.0);

    return value;
}

// One length and one endpoint technique per state, rather than a sum of unrelated
// light paths. Uniform length and technique probabilities are included in beta.
void tracePair(float2 raster, int2 offset, uint length, bool nee, inout PrimarySampler sampler,
    out float3 baseValue, out float3 shiftedValue)
{
    baseValue = shiftedValue = float3(0.0);
    RayDesc ray = gScene.camera.computeRayPinhole(raster, uniforms.frameDim).toRayDesc();
    HitInfo hit = traceScatterRay(ray);
    const int2 shiftedPixel = int2(uint2(raster)) + offset;
    bool shiftValid = all(shiftedPixel >= 0) && all(shiftedPixel < int2(uniforms.frameDim));
    RayDesc shiftedRay = gScene.camera.computeRayPinhole(raster + float2(offset), uniforms.frameDim).toRayDesc();
    HitInfo shiftedHit = makeInvalidHit();
    if (shiftValid)
        shiftedHit = traceScatterRay(shiftedRay);

    if (length == 1)
    {
        baseValue = evalHitEmission(hit, ray) * float(uniforms.maxPathLength);
        if (shiftValid)
            shiftedValue = evalHitEmission(shiftedHit, shiftedRay) * float(uniforms.maxPathLength);

        return;
    }
    if (!hit.isValid())
        return;

    shiftValid = shiftValid && shiftedHit.isValid();
    ShadingData shiftedSd = {};
    if (shiftValid)
        shiftedSd = loadShadingData(shiftedHit, shiftedRay.Origin, shiftedRay.Direction);

    const uint lengthCount = uniforms.maxPathLength - (uniforms.separateDirect != 0 ? 2u : 0u);
    float3 beta = float3(2.0 * float(lengthCount));
    float3 shiftedBeta = beta;
    ShadingData previousSd = {};
    ShadingData shiftedPreviousSd = {};
    float previousPdf = 0.0;
    float shiftedPreviousPdf = 0.0;

    for (uint vertex = 1; vertex <= length; ++vertex)
    {
        if (vertex == length)
        {
            ShadingData sd = {};
            if (hit.isValid())
                sd = loadShadingData(hit, ray.Origin, ray.Direction);
            const StandardMaterialInstance previousMaterial = gScene.materials.getMaterialInstance(previousSd);
            const BSDFProperties props = previousMaterial.getProperties(previousSd);
            const float weight = evalEmissionMisWeight(EnvMapSampler(), EmissiveUniformSampler(),
                previousSd, props.guideNormal, !props.isTransmissive, ray, hit, sd, previousPdf);
            baseValue = beta * evalHitEmission(hit, ray) * weight;
            if (shiftValid)
            {
                const StandardMaterialInstance shiftedPreviousMaterial = gScene.materials.getMaterialInstance(shiftedPreviousSd);
                const BSDFProperties shiftedProps = shiftedPreviousMaterial.getProperties(shiftedPreviousSd);
                const float shiftedWeight = evalEmissionMisWeight(EnvMapSampler(), EmissiveUniformSampler(),
                    shiftedPreviousSd, shiftedProps.guideNormal, !shiftedProps.isTransmissive,
                    shiftedRay, hit, sd, shiftedPreviousPdf);
                shiftedValue = shiftedBeta * evalHitEmission(hit, shiftedRay) * shiftedWeight;
            }

            return;
        }
        if (!hit.isValid())
            return;

        const ShadingData sd = loadShadingData(hit, ray.Origin, ray.Direction);
        const StandardMaterialInstance material = gScene.materials.getMaterialInstance(sd);
        if (vertex == 2 && shiftValid)
            shiftedSd = loadShadingData(hit, shiftedRay.Origin, shiftedRay.Direction);
        else if (vertex > 2)
            shiftedSd = sd;

        // All vertices use fixed dimension blocks, including paths that terminate
        // early. Emitter selection and surface sampling never share dimensions.
        sampler.dimension = kPathDimensions + (vertex - 1u) * kDimensionsPerVertex;
        if (nee && vertex == length - 1u)
        {
            PrimarySampler shiftedSampler = sampler;
            baseValue = beta * directLighting(sd, sampler);
            if (shiftValid)
                shiftedValue = shiftedBeta * directLighting(shiftedSd, shiftedSampler);

            return;
        }

        BSDFSample sampled;
        if (!material.sample(sd, sampler, sampled))
            return;

        const bool delta = sampled.isLobe(LobeType::Delta);
        const float3 weight = delta ? sampled.weight : material.eval(sd, sampled.wo, sampler) / sampled.pdf;
        beta *= weight;
        previousSd = sd;
        previousPdf = delta ? 0.0 : sampled.pdf;
        ray = makeScatterRay(sd, sampled);
        hit = traceScatterRay(ray);

        if (vertex <= 2 && delta)
            shiftValid = false;
        if (shiftValid && vertex == 1)
        {
            const StandardMaterialInstance shiftedMaterial = gScene.materials.getMaterialInstance(shiftedSd);
            float geometryRatio = 1.0;
            if (hit.isValid())
            {
                const ShadingData next = loadShadingData(hit, ray.Origin, ray.Direction);
                shiftValid = reconnect(sd, shiftedSd, next, shiftedRay, geometryRatio);
            }
            else
            {
                shiftedRay = ray;
                shiftedRay.Origin = computeRayOrigin(shiftedSd.posW,
                    dot(shiftedSd.faceN, sampled.wo) >= 0.0 ? shiftedSd.faceN : -shiftedSd.faceN);
                shiftValid = traceShadowRay(shiftedRay.Origin, shiftedRay.Direction, FLT_MAX);
            }
            if (shiftValid)
            {
                shiftedBeta *= shiftedMaterial.eval(shiftedSd, shiftedRay.Direction, sampler) * (geometryRatio / sampled.pdf);
                shiftedPreviousPdf = shiftedMaterial.evalPdf(shiftedSd, shiftedRay.Direction);
                shiftedPreviousSd = shiftedSd;
            }
        }
        else if (shiftValid)
        {
            const StandardMaterialInstance shiftedMaterial = gScene.materials.getMaterialInstance(shiftedSd);
            shiftedBeta *= vertex == 2 ? shiftedMaterial.eval(shiftedSd, sampled.wo, sampler) / sampled.pdf : weight;
            shiftedPreviousPdf = delta ? 0.0 : shiftedMaterial.evalPdf(shiftedSd, sampled.wo);
            shiftedPreviousSd = shiftedSd;
            shiftedRay = ray;
        }
    }
}

ExtendedPathSample evaluatePath(inout PrimarySampler sampler)
{
    if (uniforms.separateDirect != 0 && uniforms.maxPathLength < 3)
        return ExtendedPathSample();

    const float2 raster = sampleNext2D(sampler) * float2(uniforms.frameDim);
    const uint direction = uint(sampleNext1D(sampler) * 4.0);
    const uint minimumLength = uniforms.separateDirect != 0 ? 3u : 1u;
    const uint pathLength = minimumLength + uint(sampleNext1D(sampler) * float(uniforms.maxPathLength + 1u - minimumLength));
    const bool nee = sampleNext1D(sampler) < 0.5;
    const uint axis = direction / 2u;
    const int sign = (direction & 1u) == 0 ? 1 : -1;
    const int2 offset = axis == 0 ? int2(sign, 0) : int2(0, sign);
    const uint2 pixel = uint2(raster);
    const int2 neighbor = int2(pixel) + offset;
    const bool inside = all(neighbor >= 0) && all(neighbor < int2(uniforms.frameDim));
    float3 baseValue, shiftedValue;
    tracePair(raster, offset, pathLength, nee, sampler, baseValue, shiftedValue);

    ExtendedPathSample result = {};
    result.pixel = pixel.x + pixel.y * uniforms.frameDim.x;
    result.axis = axis;
    const uint2 edgePixel = uint2(sign > 0 || !inside ? int2(pixel) : neighbor);
    result.gradientPixel = edgePixel.x + edgePixel.y * uniforms.frameDim.x;
    // The sampled support contains light-carrying base paths (paper 4.2.2).
    // Failed/blocked/delta shifts are singletons; their reverse counterparts
    // supply the other side of the finite difference, with no half weight.
    if (any(baseValue > 0.0))
    {
        result.primal = baseValue * 0.25;
        if (inside)
        {
            const float multiplicity = any(shiftedValue > 0.0) ? 0.5 : 1.0;
            result.gradient = float(sign) * multiplicity * (shiftedValue - baseValue);
        }
        result.target = luminance(abs(result.gradient)) + uniforms.alpha * luminance(result.primal);
    }

    return result;
}

#endif
