#include "Rendering/Lights/EmissiveUniformSampler.slang"
#include "algorithms/shared/shaders/path_tracing_rt.slang"
#include "algorithms/shared/shaders/path_tracer_lighting.slang"
#include "photon_common.slang"

StructuredBuffer<Photon>                photons;
StructuredBuffer<uint>                  hashHeads;
[format("rgba32f")] RWTexture2D<float4> outputImage;

float3 gatherPhotons(
    const ShadingData              sd,
    const StandardMaterialInstance mi,
    uint                           instanceID,
    uint                           cameraPathLength,
    inout SampleGenerator          sg
)
{
    static const float kMinNormalCosine       = 0.9;
    static const float kMaxPlaneDistanceRatio = 0.1;
    const float        radiusSquared          = uniforms.gatherRadius * uniforms.gatherRadius;
    const int3         center                 = photonCell(sd.posW);
    float3             radiance               = float3(0.0);
    for (int z = -1; z <= 1; ++z)
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
            {
                const int3 cell = center + int3(x, y, z);
                uint       next = hashHeads[photonBucket(cell)];
                while (next != 0)
                {
                    const Photon photon = photons[next - 1u];
                    next                = photon.next;
                    // A hash collision must not count a photon again when a
                    // different neighboring cell maps to the same bucket.
                    if (any(photonCell(photon.posW) != cell) || photon.instanceID != instanceID ||
                        photon.pathLength + cameraPathLength > uniforms.maxPathLength ||
                        dot(photon.normalW, sd.faceN) < kMinNormalCosine)
                        continue;

                    const float3 offset          = photon.posW - sd.posW;
                    const float  distanceSquared = dot(offset, offset);
                    if (distanceSquared >= radiusSquared ||
                        abs(dot(offset, sd.faceN)) > uniforms.gatherRadius * kMaxPlaneDistanceRatio)
                        continue;

                    const float cosine = abs(dot(mi.sf.N, photon.wi));
                    if (cosine == 0.0)
                        continue;

                    // Material eval includes the cosine. Photon flux already
                    // measures incident energy per surface area, so remove it.
                    const float kernel = 2.0 * (1.0 - distanceSquared / radiusSquared);
                    radiance += photon.power * mi.eval(sd, photon.wi, sg) * (kernel / cosine);
                }
            }

    return radiance / (M_PI * radiusSquared * float(uniforms.photonsPerFrame));
}

float3 traceCamera(RayDesc ray, inout SampleGenerator sg)
{
    EnvMapSampler          envMapSampler   = {};
    EmissiveUniformSampler emissiveSampler = {};
    float3                 radiance        = float3(0.0);
    float3                 throughput      = float3(1.0);
    for (uint pathLength = 1; pathLength <= uniforms.maxPathLength; ++pathLength)
    {
        const HitInfo hit = traceScatterRay(ray);
        if (!hit.isValid())
        {
            radiance += throughput * envMapSampler.eval(ray.Direction);

            break;
        }

        const ShadingData              sd = loadShadingData(hit, ray.Origin, ray.Direction);
        const StandardMaterialInstance mi = gScene.materials.getMaterialInstance(sd);
        radiance += throughput * mi.getProperties(sd).emission;
        if (pathLength == uniforms.maxPathLength)
            break;

        const uint lobes = mi.getLobeTypes(sd);
        if ((lobes & uint(LobeType::NonDelta)) != 0)
        {
            // Continuous paths end at this merge. There is no competing BSDF
            // direct-light strategy, so NEE uses its full, unweighted estimate.
            radiance += throughput * evalDirectLighting(envMapSampler, emissiveSampler, sd, mi, false, sg);
            if (pathLength + 2u <= uniforms.maxPathLength)
                radiance += throughput * gatherPhotons(sd, mi, hit.getTriangleHit().instanceID.index, pathLength, sg);
        }
        if ((lobes & uint(LobeType::Delta)) == 0)
            break;

        // Mixed diffuse/delta materials receive the continuous estimate above
        // and sample only the delta continuation, retaining its mixture weight.
        BSDFSample sampled;
        if (!mi.sample(sd, sg, sampled) || !sampled.isLobe(LobeType::Delta) || !any(sampled.weight > 0.0))
            break;

        throughput *= sampled.weight;
        ray = makeScatterRay(sd, sampled);
    }

    return radiance;
}

[shader("raygeneration")]
void raygenMain()
{
    const uint2     pixel    = DispatchRaysIndex().xy;
    const uint2     frameDim = DispatchRaysDimensions().xy;
    SampleGenerator sg       = createPathSampleGenerator(pixel, frameDim.x, uniforms.sampleIndex * 2u + 1u);
    const RayDesc   ray      = gScene.camera.computeRayPinhole(float2(pixel) + sampleNext2D(sg), frameDim).toRayDesc();
    outputImage[pixel]       = float4(traceCamera(ray, sg), 1.0);
}
