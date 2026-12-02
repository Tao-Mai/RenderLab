#include "algorithms/shared/shaders/path_tracing_rt.slang"
#include "algorithms/shared/shaders/light_emission.slang"
#include "photon_common.slang"

RWStructuredBuffer<Photon> photons;
RWStructuredBuffer<uint>   hashHeads;

float3 photonScatterWeight(
    const ShadingData sd, const StandardMaterialInstance mi, const BSDFSample sampled, inout SampleGenerator sg
)
{
    if (sampled.isLobe(LobeType::Delta))
    {
        const float denominator = abs(dot(sd.V, sd.faceN) * dot(sampled.wo, mi.sf.N));
        if (denominator == 0.0)
            return float3(0.0);

        float correction = abs(dot(sd.V, mi.sf.N) * dot(sampled.wo, sd.faceN)) / denominator;
        if (sampled.isLobe(LobeType::Transmission))
            correction /= mi.data.eta * mi.data.eta;

        return sampled.weight * correction;
    }

    // Evaluate the adjoint operator from the reversed material. This handles
    // refraction and shading normals with the same conventions as BDPT.
    const float denominator = abs(dot(sd.faceN, sd.V));
    if (denominator == 0.0 || sampled.pdf == 0.0)
        return float3(0.0);

    ShadingData reverseSd                    = sd;
    reverseSd.V                              = sampled.wo;
    reverseSd.frontFacing                    = dot(sampled.wo, sd.faceN) >= 0.0;
    const StandardMaterialInstance reverseMi = gScene.materials.getMaterialInstance(reverseSd);

    return reverseMi.eval(reverseSd, sd.V, sg) * (abs(dot(sd.faceN, sampled.wo)) / (denominator * sampled.pdf));
}

void tracePhoton(uint photonIndex, inout SampleGenerator sg)
{
    RayDesc ray;
    float3  power;
    if (!sampleLightEmission(uniforms.sceneCenter, uniforms.sceneRadius, sg, ray, power))
        return;

    for (uint pathLength = 1; pathLength < uniforms.maxPathLength; ++pathLength)
    {
        const HitInfo hit = traceScatterRay(ray);
        if (!hit.isValid())
            break;

        const ShadingData              sd = loadShadingData(hit, ray.Origin, ray.Direction);
        const StandardMaterialInstance mi = gScene.materials.getMaterialInstance(sd);
        // First-hit photons represent direct lighting, which the camera samples
        // explicitly. Subsequent hits include caustics and diffuse interreflection.
        if (pathLength >= 2 && (mi.getLobeTypes(sd) & uint(LobeType::NonDelta)) != 0)
        {
            const uint index  = photonIndex * (uniforms.maxPathLength - 2u) + pathLength - 2u;
            Photon     photon = {};
            photon.posW       = sd.posW;
            photon.wi         = -ray.Direction;
            photon.pathLength = pathLength;
            photon.power      = power;
            photon.instanceID = hit.getTriangleHit().instanceID.index;
            photon.normalW    = sd.faceN;
            InterlockedExchange(hashHeads[photonBucket(photonCell(sd.posW))], index + 1u, photon.next);
            photons[index] = photon;
        }
        if (pathLength + 1u == uniforms.maxPathLength)
            break;

        BSDFSample sampled;
        if (!mi.sample(sd, sg, sampled))
            break;

        power *= photonScatterWeight(sd, mi, sampled, sg);
        if (!any(power > 0.0))
            break;

        ray = makeScatterRay(sd, sampled);
    }
}

[shader("raygeneration")]
void raygenMain()
{
    const uint      photonIndex = DispatchRaysIndex().x;
    SampleGenerator sg          = SampleGenerator(photonIndex, uniforms.sampleIndex * 2u);
    tracePhoton(photonIndex, sg);
}
