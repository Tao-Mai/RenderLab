#ifndef RENDERLAB_GDPT_PATH_SHIFT_SLANG
#define RENDERLAB_GDPT_PATH_SHIFT_SLANG

#include "algorithms/shared/shaders/path_tracing_inline.slang"

struct GdptVertex
{
    ShadingData sd;
    StandardMaterialInstance material;
    BSDFProperties properties;
    bool diffuse;

    __init()
    {
        sd = {};
        material = StandardMaterialInstance(ShadingFrame(), StandardBSDFData(), float3(0.0), false);
        properties = {};
        diffuse = false;
    }
};

GdptVertex loadGdptVertex(HitInfo hit, RayDesc ray, float roughnessThreshold)
{
    GdptVertex vertex = {};
    vertex.sd = loadShadingData(hit, ray.Origin, ray.Direction);
    vertex.material = gScene.materials.getMaterialInstance(vertex.sd);
    vertex.properties = vertex.material.getProperties(vertex.sd);
    const bool hasStraightThroughDelta = vertex.material.data.eta == 1.0
        && vertex.material.data.specularTransmission > 0.0;
    vertex.diffuse = vertex.properties.roughness > roughnessThreshold && !hasStraightThroughDelta;

    return vertex;
}

struct GdptScatter
{
    float3 direction;
    float3 numerator;  // BSDF times cosine, or the discrete delta coefficient.
    float pdf;         // Solid-angle density or discrete probability mass.
};

RayDesc makeGdptRay(ShadingData sd, float3 direction)
{
    RayDesc ray;
    ray.Origin = computeRayOrigin(sd.posW, dot(sd.faceN, direction) >= 0.0 ? sd.faceN : -sd.faceN);
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = FLT_MAX;

    return ray;
}

GdptScatter evaluateGdptScatter(GdptVertex vertex, float3 direction, inout SampleGenerator sampler)
{
    GdptScatter scatter;
    scatter.direction = direction;
    scatter.numerator = vertex.material.eval(vertex.sd, direction, sampler);
    scatter.pdf = vertex.material.evalPdf(vertex.sd, direction);

    return scatter;
}

bool refractGdptHalfVector(float3 wi, float3 halfVector, float eta, out float3 direction)
{
    const float wiDotH = dot(wi, halfVector);
    const float sinThetaSquared = eta * eta * max(0.0, 1.0 - wiDotH * wiDotH);
    direction = float3(0.0);
    if (wiDotH <= 0.0 || sinThetaSquared >= 1.0)
        return false;

    direction = (eta * wiDotH - sqrt(1.0 - sinThetaSquared)) * halfVector - eta * wi;

    return direction.z < 0.0;
}

// Sum the probability masses and values of coincident delta lobes. The standard
// BSDF's continuous PDF is zero on these sampled events.
GdptScatter evaluateGdptDelta(GdptVertex vertex, bool transmission)
{
    const StandardMaterialInstance material = vertex.material;
    const float3 wi = material.sf.toLocal(vertex.sd.V);
    const StandardBSDF bsdf = StandardBSDF(wi, material.data, material.thinSurface);
    const float opaque = 1.0 - material.data.specularTransmission;
    const float eta = material.data.eta;
    const float3 halfVector = float3(0.0, 0.0, 1.0);
    float cosThetaT;
    const float fresnel = evalFresnelDielectric(eta, wi.z, cosThetaT);
    GdptScatter scatter = {};

    float3 wo;
    if (transmission)
    {
        if (bsdf.transmissionAlpha != 0.0 || !refractGdptHalfVector(wi, halfVector, eta, wo))
            return scatter;

        scatter.pdf = bsdf.pSpecularTransmission * (1.0 - fresnel);
        scatter.numerator = bsdf.transmissionAlbedo * (material.data.specularTransmission * (1.0 - fresnel) * eta * eta);
    }
    else
    {
        wo = float3(-wi.xy, wi.z);
        if (bsdf.alpha == 0.0)
        {
            scatter.pdf += bsdf.pSpecularReflection;
            scatter.numerator += opaque * evalFresnelSchlick(material.data.specular, 1.0, wi.z);
        }
        if (bsdf.transmissionAlpha == 0.0)
        {
            scatter.pdf += bsdf.pSpecularTransmission * fresnel;
            scatter.numerator += material.data.specularTransmission * fresnel;
        }
    }

    scatter.direction = material.sf.fromLocal(wo);
    if (!isValidHemisphereReflectionOrTransmission(vertex.sd, material.sf, wi, wo, scatter.direction))
        return GdptScatter();

    return scatter;
}

bool shiftGdptHalfVector(GdptVertex base, GdptVertex offset, float3 baseDirection,
    out float3 direction, out float logJacobian)
{
    const float3 baseWi = base.material.sf.toLocal(base.sd.V);
    const float3 baseWo = base.material.sf.toLocal(baseDirection);
    const float3 offsetWi = offset.material.sf.toLocal(offset.sd.V);
    float3 offsetWo;
    direction = float3(0.0);
    logJacobian = 0.0;

    if (baseWo.z > 0.0)
    {
        // Local-frame half-vector copying gives the reflection Jacobian in Eq. 11.
        const float3 halfVector = normalize(baseWi + baseWo);
        const float baseCos = dot(baseWi, halfVector);
        const float offsetCos = dot(offsetWi, halfVector);
        offsetWo = 2.0 * offsetCos * halfVector - offsetWi;
        if (offsetCos <= 0.0 || offsetWo.z <= 0.0)
            return false;

        logJacobian = log(offsetCos) - log(baseCos);
    }
    else
    {
        const float baseEta = base.material.data.eta;
        const float offsetEta = offset.material.data.eta;
        if (baseEta == 1.0 || offsetEta == 1.0)
            return false;

        const float3 baseSum = baseWo + baseEta * baseWi;
        const float3 halfVector = normalize(baseSum) * sign(baseSum.z);
        float3 reverseWo;
        const float kInverseDirectionTolerance = 1e-5;
        if (!refractGdptHalfVector(baseWi, halfVector, baseEta, reverseWo)
            || dot(baseWo, reverseWo) < 1.0 - kInverseDirectionTolerance
            || !refractGdptHalfVector(offsetWi, halfVector, offsetEta, offsetWo))
            return false;

        // Refraction Jacobian in Eq. 12. Failed refraction gives no inverse branch.
        const float3 offsetSum = offsetWo + offsetEta * offsetWi;
        logJacobian = log(dot(offsetSum, offsetSum)) - log(dot(baseSum, baseSum))
            + log(abs(dot(baseWo, halfVector))) - log(abs(dot(offsetWo, halfVector)));
    }

    direction = offset.material.sf.fromLocal(offsetWo);

    return isValidHemisphereReflectionOrTransmission(offset.sd, offset.material.sf, offsetWi, offsetWo, direction);
}

bool reconnectGdptPath(GdptVertex base, GdptVertex offset, RayDesc baseRay, HitInfo hit,
    ShadingData endpoint, out RayDesc ray, out float logJacobian)
{
    logJacobian = 0.0;
    if (!hit.isValid())
    {
        ray = makeGdptRay(offset.sd, baseRay.Direction);

        return traceShadowRay(ray.Origin, ray.Direction, FLT_MAX);
    }

    const float3 baseSegment = endpoint.posW - base.sd.posW;
    const float3 offsetSegment = endpoint.posW - offset.sd.posW;
    const float baseDistanceSquared = dot(baseSegment, baseSegment);
    const float offsetDistanceSquared = dot(offsetSegment, offsetSegment);
    ray = {};
    if (min(baseDistanceSquared, offsetDistanceSquared) <= FLT_MIN)
        return false;

    ray = makeGdptRay(offset.sd, offsetSegment * rsqrt(offsetDistanceSquared));
    const float baseCos = abs(dot(endpoint.faceN, baseSegment * rsqrt(baseDistanceSquared)));
    const float offsetCos = abs(dot(endpoint.faceN, ray.Direction));
    if (min(baseCos, offsetCos) <= FLT_MIN)
        return false;

    // Eq. 13 converts between the two solid angles subtended by the same surface point.
    logJacobian = log(offsetCos) - log(baseCos) + log(baseDistanceSquared) - log(offsetDistanceSquared);

    return traceShadowRay(ray.Origin, ray.Direction, sqrt(offsetDistanceSquared));
}

#endif
