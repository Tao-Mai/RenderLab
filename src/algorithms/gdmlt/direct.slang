#include "path_pair.slang"

struct DirectParams
{
    float sampleWeight;
};

ConstantBuffer<DirectParams> directParams;
[format("rgba32f")] RWTexture2D<float4> direct;

[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uniforms.frameDim))
        return;

    float3 value = float3(0.0);
    if (uniforms.separateDirect != 0)
    {
        SampleGenerator sampler = createPathSampleGenerator(id.xy, uniforms.frameDim.x, uniforms.frameIndex ^ uniforms.seed);
        const RayDesc primaryRay = gScene.camera.computeRayPinhole(float2(id.xy) + sampleNext2D(sampler), uniforms.frameDim).toRayDesc();
        const HitInfo primaryHit = traceScatterRay(primaryRay);
        value = evalHitEmission(primaryHit, primaryRay);
        if (primaryHit.isValid() && uniforms.maxPathLength >= 2)
        {
            const ShadingData sd = loadShadingData(primaryHit, primaryRay.Origin, primaryRay.Direction);
            const StandardMaterialInstance material = gScene.materials.getMaterialInstance(sd);
            value += evalDirectLighting(EnvMapSampler(), EmissiveUniformSampler(), sd, material, true, sampler);
            BSDFSample sampled;
            if (material.sample(sd, sampler, sampled))
            {
                const RayDesc ray = makeScatterRay(sd, sampled);
                const HitInfo hit = traceScatterRay(ray);
                ShadingData hitSd = {};
                if (hit.isValid())
                    hitSd = loadShadingData(hit, ray.Origin, ray.Direction);
                const bool delta = sampled.isLobe(LobeType::Delta);
                const BSDFProperties props = material.getProperties(sd);
                const float mis = evalEmissionMisWeight(EnvMapSampler(), EmissiveUniformSampler(),
                    sd, props.guideNormal, !props.isTransmissive, ray, hit, hitSd, delta ? 0.0 : sampled.pdf);
                const float3 weight = delta ? sampled.weight : material.eval(sd, sampled.wo, sampler) / sampled.pdf;
                value += weight * evalHitEmission(hit, ray) * mis;
            }
        }
    }
    // Reset never reads uninitialized history.
    const float w = directParams.sampleWeight;
    direct[id.xy] = float4(w == 1.0 ? value : lerp(direct[id.xy].rgb, value, w), 1.0);
}
