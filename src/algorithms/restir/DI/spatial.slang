#include "algorithms/restir/DI/common.slang"

static const uint  kSpatialSampleCount = 5;
static const float kSpatialRadius = 32.f;
static const uint  kSpatialSeedSalt = 0x9e3779b9u;

struct SpatialUniforms
{
    uint sampleSeed;
};

ConstantBuffer<SpatialUniforms> uniforms;
Texture2D<PackedHitInfo>      vbuffer;
StructuredBuffer<Reservoir>   temporalReservoirs;
RWStructuredBuffer<Reservoir> reservoirHistory;

[format("rgba32f")]
RWTexture2D<float4> outputImage;

[shader("raygeneration")]
void raygenMain()
{
    const uint2     pixel = DispatchRaysIndex().xy;
    const uint2     frameDim = DispatchRaysDimensions().xy;
    SampleGenerator state = createPathSampleGenerator(pixel, frameDim.x, uniforms.sampleSeed ^ kSpatialSeedSalt);

    const uint    index = pixel.x + pixel.y * frameDim.x;
    const RayDesc ray = gScene.camera.computeRayPinhole(pixel, frameDim).toRayDesc();
    const HitInfo hit = HitInfo(vbuffer.Load(int3(pixel, 0)));
    Reservoir     merged = {};

    if (!hit.isValid())
    {
        EnvMapSampler envMapSampler = {};
        reservoirHistory[index] = merged;
        outputImage[pixel] = float4(envMapSampler.eval(ray.Direction), 1.f);
        return;
    }

    const ShadingData              sd = loadShadingData(hit, ray.Origin, ray.Direction);
    const StandardMaterialInstance mi = gScene.materials.getMaterialInstance(sd);
    const float                    depth = mul(gScene.camera.data.viewProjMat, float4(sd.posW, 1.f)).w;
    float3                         radiance = mi.getProperties(sd).emission;

    // 第一遍：自身加空间邻居。缓存通过表面匹配的像素，第二遍使用完全相同的一批来源�?
    uint2             sourcePixels[kSpatialSampleCount + 1];
    uint              sourceCount = 0;
    float             allWeight = 0.f;
    DirectLightSample selectedSample = {};
    float3            selectedContribution = float3(0.f);

    for (uint i = 0; i <= kSpatialSampleCount; ++i)
    {
        uint2 sourcePixel = pixel;
        if (i > 0)
        {
            const float2 u = sampleNext2D(state);
            const float  radius = kSpatialRadius * sqrt(u.x);
            const float  angle = 2.f * M_PI * u.y;
            const int2   neighborPixel = int2(pixel) + int2(round(radius * float2(cos(angle), sin(angle))));
            if (any(neighborPixel < 0) || any(neighborPixel >= int2(frameDim)) || all(neighborPixel == int2(pixel)))
                continue;

            const HitInfo neighborHit = HitInfo(vbuffer.Load(int3(neighborPixel, 0)));
            if (!neighborHit.isValid())
                continue;

            const VertexData neighbor = gScene.getVertexData(neighborHit.getTriangleHit());
            const float      neighborDepth = mul(gScene.camera.data.viewProjMat, float4(neighbor.posW, 1.f)).w;
            if (dot(sd.frame.N, neighbor.normalW) < kNormalThreshold ||
                abs(depth - neighborDepth) > kDepthThreshold * max(depth, neighborDepth))
                continue;

            sourcePixel = uint2(neighborPixel);
        }

        const uint      sourceIndex = sourcePixel.x + sourcePixel.y * frameDim.x;
        const Reservoir source = temporalReservoirs[sourceIndex];
        sourcePixels[sourceCount++] = sourcePixel;

        // 零权重来源也保留 M，并参与第二遍的 support 检查�?
        merged.M += source.M;
        if (source.UCW <= 0.f)
            continue;

        DirectLightSample sourceSample;
        if (!sampleSelectedLight(sd.posW, source.Light, sourceSample))
            continue;

        const float3 contribution = mi.eval(sd, sourceSample.direction, state) * sourceSample.incident;
        const float  target = luminance(contribution);
        const float  weight = source.UCW * target * source.M;
        allWeight += weight;

        if (sampleNext1D(state) * allWeight < weight)
        {
            merged.Light = source.Light;
            merged.target = target;
            selectedSample = sourceSample;
            selectedContribution = contribution;
        }
    }

    if (allWeight <= 0.f)
    {
        reservoirHistory[index] = merged;
        outputImage[pixel] = float4(radiance, 1.f);

        return;
    }

    // 第二遍：自身 target 已非零，只追踪一次可见性，并缓存给 final 使用�?
    const float3 shadowNormal = dot(sd.faceN, selectedSample.direction) >= 0.f ? sd.faceN : -sd.faceN;
    const float3 shadowOrigin = computeRayOrigin(sd.posW, shadowNormal);
    const bool   visibleAtCurrent = traceShadowRay(shadowOrigin, selectedSample.direction, selectedSample.distance);
    uint         visibleM = visibleAtCurrent ? temporalReservoirs[index].M : 0;

    for (uint i = 1; i < sourceCount; ++i)
    {
        const uint2                    sourcePixel = sourcePixels[i];
        const uint                     sourceIndex = sourcePixel.x + sourcePixel.y * frameDim.x;
        const HitInfo                  sourceHit = HitInfo(vbuffer.Load(int3(sourcePixel, 0)));
        const RayDesc                  sourceRay = gScene.camera.computeRayPinhole(sourcePixel, frameDim).toRayDesc();
        const ShadingData              sourceSd = loadShadingData(sourceHit, sourceRay.Origin, sourceRay.Direction);
        const StandardMaterialInstance sourceMi = gScene.materials.getMaterialInstance(sourceSd);

        DirectLightSample sourceSample;
        if (!sampleSelectedLight(sourceSd.posW, merged.Light, sourceSample))
            continue;

        const float sourceTarget = luminance(sourceMi.eval(sourceSd, sourceSample.direction, state) * sourceSample.incident);
        if (sourceTarget <= 0.f)
            continue;

        const float3 sourceShadowNormal = dot(sourceSd.faceN, sourceSample.direction) >= 0.f ? sourceSd.faceN : -sourceSd.faceN;
        const float3 sourceShadowOrigin = computeRayOrigin(sourceSd.posW, sourceShadowNormal);
        if (traceShadowRay(sourceShadowOrigin, sourceSample.direction, sourceSample.distance))
            visibleM += temporalReservoirs[sourceIndex].M;
    }

    // M 保留全部来源的样本数；UCW 仅用 target 非零且可见该样本的来�?M 归一化�?
    merged.UCW = allWeight / merged.target / visibleM;

    // �?local 一致：spatial 合并后本像素不可见则清零 UCW、保�?M；后续复用按来源表面�?support 归一化�?
    if (!visibleAtCurrent)
        merged.UCW = 0.f;

    // Final：复用本像素缓存的可见性和贡献，UCW 已归一化，不再除以 M �?target�?
    if (visibleAtCurrent)
        radiance += selectedContribution * merged.UCW;

    reservoirHistory[index] = merged;
    outputImage[pixel] = float4(radiance, 1.f);
}
