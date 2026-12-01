#include "Rendering/Lights/EmissiveLightSamplerHelpers.slang"
#include "Rendering/Lights/EnvMapSampler.slang"
#include "Rendering/Lights/LightHelpers.slang"
#include "Utils/Color/ColorHelpers.slang"
#include "passes/shared/path_tracing.slang"

struct PathTracingUniforms
{
    uint sampleSeed;
    uint spatialPass;
    uint localAnalyticLightCount;
};

enum class LightGroup : uint
{
    None = 0,
    Emissive = 1,
    Analytic = 2,
    Environment = 3,
};

// Matches the layout in RestirPathTracer.cpp.
struct LightSampleRef
{
    LightGroup group;
    uint       lightIndex; // Index within the selected group.
    float2     uv;         // Uniform random coordinates used to replay the sample.
};

struct Reservoir
{
    LightSampleRef selectedLight;
    float          selectedtarget;
    float          UCW;
    uint           M;
    uint           padding;
};

struct DirectLightSample
{
    float3 direction;
    float  distance;
    float3 incident; // Incident radiance divided by the within-light PDF.
};

// Initial light-candidate budgets from Falcor RTXDI::Options.
static const uint  kLocalLightCandidateCount = 24;
static const uint  kInfiniteLightCandidateCount = 8;
static const uint  kEnvLightCandidateCount = 8;
static const uint  kMaxHistoryLength = 20;
static const uint  kSpatialSampleCount = 5;
static const float kSpatialRadius = 32.f;
static const float kNormalThreshold = 0.5f;
static const float kDepthThreshold = 0.1f;
static const uint  kSpatialSeedSalt = 0x9e3779b9u;

ConstantBuffer<PathTracingUniforms> uniforms;
RWStructuredBuffer<Reservoir>       reservoirHistory;
RWStructuredBuffer<Reservoir>       temporalReservoirs;
StructuredBuffer<Reservoir>         previousReservoirs;

Texture2D<PackedHitInfo> vbuffer;
Texture2D<PackedHitInfo> previousVbuffer;

[format("rgba32f")]
RWTexture2D<float4> outputImage;

bool sampleSelectedLight(const float3 posW, const LightSampleRef light, out DirectLightSample sample)
{
    sample = {};
    if (light.group == LightGroup::Emissive)
    {
        TriangleLightSample triangle;
        if (!sampleTriangle(posW, light.lightIndex, light.uv, triangle))
            return false;

        sample.direction = triangle.dir;
        sample.distance = triangle.distance;
        sample.incident = triangle.Le / triangle.pdf;

        return true;
    }

    if (light.group == LightGroup::Analytic)
    {
        const LightData     lightData = gScene.getLight(light.lightIndex);
        const LightType     type = LightType(lightData.type);
        AnalyticLightSample analytic;
        bool                valid;
        if (type == LightType::Rect)
            valid = sampleRectAreaLight(posW, lightData, light.uv, analytic);
        else if (type == LightType::Point)
            valid = samplePointLight(posW, lightData, analytic);
        else
            valid = sampleDirectionalLight(posW, lightData, analytic);

        if (!valid)
            return false;

        sample.direction = analytic.dir;
        sample.distance = analytic.distance;
        sample.incident = analytic.Li;

        return true;
    }

    EnvMapSampler envMapSampler = {};
    EnvMapSample  environment;
    if (!envMapSampler.sample(light.uv, environment))
        return false;

    sample.direction = environment.dir;
    sample.distance = kMaxLightDistance;
    sample.incident = environment.Le / environment.pdf;

    return true;
}

Reservoir getHistoryReservoir(
    StructuredBuffer<Reservoir> previousReservoirs,
    Texture2D<PackedHitInfo>    previousVbuffer,
    const HitInfo               hit,
    const float3                normalW,
    const uint2                 frameDim,
    out HitInfo                 historyHit,
    inout SampleGenerator       state
)
{
    const Reservoir kEmptyReservoir = {};
    historyHit = makeInvalidHit();

    static const uint  kSearchCount = 9;
    static const float kSearchRadius = 4.f;

    const float3 previousPosW = gScene.getPrevPosW(hit.getTriangleHit());
    const float4 previousClip = mul(gScene.camera.data.prevViewProjMat, float4(previousPosW, 1.f));
    if (previousClip.w <= 0.f)
        return kEmptyReservoir;

    // RTXDI DI temporal lookup, with permutation sampling and checkerboarding disabled.
    // UV coordinates address pixel corners; RTXDI rounds coordinates measured from pixel centers.
    const float2 previousUv = (previousClip.xy / previousClip.w) * float2(0.5f, -0.5f) + 0.5f;
    const float2 previousPosition = previousUv * float2(frameDim) - 0.5f;
    const int2   previousPixel = int2(round(previousPosition + sampleNext2D(state) - 0.5f));

    // For the perspective camera, clip W is positive linear view depth in the previous frame.
    const float expectedDepth = previousClip.w;
    for (uint i = 0; i < kSearchCount; ++i)
    {
        int2 offset = int2(0);
        if (i > 0)
            offset = int2((sampleNext2D(state) - 0.5f) * kSearchRadius);

        const int2 candidatePixel = previousPixel + offset;
        if (any(candidatePixel < 0) || any(candidatePixel >= int2(frameDim)))
            continue;

        const HitInfo previousHit = HitInfo(previousVbuffer.Load(int3(candidatePixel, 0)));
        if (!previousHit.isValid())
            continue;

        const TriangleHit triangleHit = previousHit.getTriangleHit();

        // 检查深度
        const float3 candidatePosW = gScene.getPrevPosW(triangleHit);
        const float  candidateDepth = max(0.f, mul(gScene.camera.data.prevViewProjMat, float4(candidatePosW, 1.f)).w);

        if (abs(expectedDepth - candidateDepth) > kDepthThreshold * max(expectedDepth, candidateDepth))
            continue;

        // 检查法线
        const uint3  indices = gScene.getIndices(triangleHit.instanceID, triangleHit.primitiveIndex);
        const float3 barycentrics = triangleHit.getBarycentricWeights();
        const float3 normal = gScene.getVertex(indices.x).normal * barycentrics.x + gScene.getVertex(indices.y).normal * barycentrics.y +
                              gScene.getVertex(indices.z).normal * barycentrics.z;

        const uint     matrixID = gScene.getGeometryInstance(triangleHit.instanceID).globalMatrixID;
        const float3x3 previousWorld = float3x3(gScene.loadPrevWorldMatrix(matrixID));
        const float3x3 cofactors = float3x3(
            cross(previousWorld[1], previousWorld[2]), cross(previousWorld[2], previousWorld[0]), cross(previousWorld[0], previousWorld[1])
        );

        const float  determinant = dot(previousWorld[0], cofactors[0]);
        const float3 previousNormalW = normalize(mul(cofactors, normal) * sign(determinant));

        if (dot(normalW, previousNormalW) < kNormalThreshold)
            continue;

        // Match the surface first; a zero-weight reservoir still carries its sample count.
        const uint previousIndex = uint(candidatePixel.x) + uint(candidatePixel.y) * frameDim.x;
        historyHit = previousHit;

        return previousReservoirs[previousIndex];
    }

    return kEmptyReservoir;
}

Reservoir evalDL<MaterialInstance : IMaterialInstance>(const ShadingData sd, const MaterialInstance mi, inout SampleGenerator state)
{
    Reservoir local = {};

    float3 direction = float3(0.f);
    float  distance = 0.0f;

    const uint emissiveCount = USE_EMISSIVE_LIGHTS != 0 ? gScene.lightCollection.getTriangleCount() : 0u;
    const uint localAnalyticCount = USE_ANALYTIC_LIGHTS != 0 ? uniforms.localAnalyticLightCount : 0u;
    const uint localLightCount = emissiveCount + localAnalyticCount;
    const uint infiniteLightCount = USE_ANALYTIC_LIGHTS != 0 ? gScene.getLightCount() - localAnalyticCount : 0u;
    const uint localCandidateCount = localLightCount > 0 ? kLocalLightCandidateCount : 0u;
    const uint infiniteCandidateCount = infiniteLightCount > 0 ? kInfiniteLightCandidateCount : 0u;
    const uint envCandidateCount = HAS_ENV != 0 ? kEnvLightCandidateCount : 0u;
    const uint candidateCount = localCandidateCount + infiniteCandidateCount + envCandidateCount;

    for (uint i = 0; i < candidateCount; ++i)
    {
        LightSampleRef light;
        float          invSourcePdf;

        if (i < localCandidateCount)
        {
            // Local pool: emissive triangles, followed by point/rectangle lights.
            const uint lightIndex = min(uint(sampleNext1D(state) * localLightCount), localLightCount - 1u);
            light.group = lightIndex < emissiveCount ? LightGroup::Emissive : LightGroup::Analytic;
            light.lightIndex = lightIndex < emissiveCount ? lightIndex : lightIndex - emissiveCount;
            invSourcePdf = float(localLightCount) * float(candidateCount) / float(localCandidateCount);
        }
        else if (i < localCandidateCount + infiniteCandidateCount)
        {
            light.group = LightGroup::Analytic;
            light.lightIndex = localAnalyticCount + min(uint(sampleNext1D(state) * infiniteLightCount), infiniteLightCount - 1u);
            invSourcePdf = float(infiniteLightCount) * float(candidateCount) / float(infiniteCandidateCount);
        }
        else
        {
            light.group = LightGroup::Environment;
            light.lightIndex = 0u;
            invSourcePdf = float(candidateCount) / float(envCandidateCount);
        }

        light.uv = sampleNext2D(state);

        // Fixed per-pool budgets use q(light) = (poolCandidates / candidateCount) / poolLightCount.
        // Include that fraction in the weight before the final normalization by M.
        ++local.M;

        // 灯内采样
        DirectLightSample dls;
        if (!sampleSelectedLight(sd.posW, light, dls))
            continue;

        const float3 contribution = mi.eval(sd, dls.direction, state) * dls.incident;

        if (!any(contribution > 0.f))
            continue;

        // 添加到蓄水池，并筛选
        const float target = luminance(contribution);
        const float weight = target * invSourcePdf;
        local.UCW += weight;

        if (sampleNext1D(state) * local.UCW < weight)
        {
            local.selectedLight = light;
            local.selectedtarget = target;

            direction = dls.direction;
            distance = dls.distance;
        }
    }

    if (local.selectedLight.group == LightGroup::None)
        return local;

    local.UCW /= local.M * local.selectedtarget;

    const float3 shadowOrigin = computeRayOrigin(sd.posW, dot(sd.faceN, direction) >= 0.f ? sd.faceN : -sd.faceN);

    // 不可见则将整个蓄水池权重都设为0，后续无法再选中，support不同会有偏
    // 避免不可见样本一直传播
    if (!traceShadowRay(shadowOrigin, direction, distance))
    {
        local.UCW = 0.0;
    }

    return local;
}


[shader("anyhit")]
void scatterAnyHitMain(inout ScatterRayPayload payload, BuiltInTriangleIntersectionAttributes attributes)
{
    if (alphaTest(getGeometryInstanceID(), PrimitiveIndex(), attributes))
        IgnoreHit();
}

[shader("anyhit")]
void visibilityAnyHitMain(inout ShadowRayData payload, BuiltInTriangleIntersectionAttributes attributes)
{
    if (alphaTest(getGeometryInstanceID(), PrimitiveIndex(), attributes))
        IgnoreHit();
}

void localAndTemporal(const uint2 pixel, const uint2 frameDim, inout SampleGenerator state)
{
    const uint    index = pixel.x + pixel.y * frameDim.x;
    const HitInfo hit = HitInfo(vbuffer.Load(int3(pixel, 0)));
    Reservoir     merged = {};

    if (!hit.isValid())
    {
        temporalReservoirs[index] = merged;

        return;
    }

    // 当前表面与初始候选。
    const RayDesc                  ray = gScene.camera.computeRayPinhole(pixel, frameDim).toRayDesc();
    const ShadingData              sd = loadShadingData(hit, ray.Origin, ray.Direction);
    const StandardMaterialInstance mi = gScene.materials.getMaterialInstance(sd);
    const Reservoir                local = evalDL(sd, mi, state);

    // 匹配历史表面，截断历史样本数。
    HitInfo   historyHit;
    Reservoir history = getHistoryReservoir(
        previousReservoirs, previousVbuffer, hit, sd.frame.N, frameDim, historyHit, state
    );

    history.M = min(history.M, kMaxHistoryLength * local.M);
    merged.M = local.M + history.M;

    // 在当前表面重新评估历史样本的 target。
    float             sourceTarget = 0.f;
    DirectLightSample sourceSample = {};
    if (history.UCW > 0.f && sampleSelectedLight(sd.posW, history.selectedLight, sourceSample))
        sourceTarget = luminance(mi.eval(sd, sourceSample.direction, state) * sourceSample.incident);

    const float sourceWeight = history.M * sourceTarget * history.UCW;
    const float localWeight = local.M * local.selectedtarget * local.UCW;
    const float allWeight = sourceWeight + localWeight;

    if (allWeight <= 0.f)
    {
        temporalReservoirs[index] = merged;

        return;
    }

    // 按权重选择样本，再检查它在另一表面的 support。
    const bool selectedLocal = sampleNext1D(state) * allWeight < localWeight;
    const uint selectedM = selectedLocal ? local.M : history.M;
    merged.selectedLight = selectedLocal ? local.selectedLight : history.selectedLight;
    merged.selectedtarget = selectedLocal ? local.selectedtarget : sourceTarget;

    bool supportedAtOtherSurface = false;
    if (selectedLocal)
    {
        if (history.M > 0)
        {
            // 几何、材质或光源变化会清空历史；有效历史只需恢复上一帧观察方向。
            const TriangleHit historyTriangle = historyHit.getTriangleHit();
            const VertexData  historyVertex = gScene.getVertexData(historyTriangle);
            const ShadingData historySd = gScene.materials.prepareShadingData(
                historyVertex, gScene.getMaterialID(historyTriangle.instanceID),
                normalize(gScene.camera.data.prevPosW - historyVertex.posW)
            );
            const StandardMaterialInstance historyMi = gScene.materials.getMaterialInstance(historySd);

            DirectLightSample historySample;
            if (sampleSelectedLight(historySd.posW, local.selectedLight, historySample))
            {
                const float historyTarget = luminance(
                    historyMi.eval(historySd, historySample.direction, state) * historySample.incident
                );
                if (historyTarget > 0.f)
                {
                    const float3 shadowNormal = dot(historySd.faceN, historySample.direction) >= 0.f
                        ? historySd.faceN : -historySd.faceN;
                    const float3 shadowOrigin = computeRayOrigin(historySd.posW, shadowNormal);
                    supportedAtOtherSurface = traceShadowRay(shadowOrigin, historySample.direction, historySample.distance);
                }
            }
        }
    }
    else if (sourceTarget > 0.f)
    {
        const float3 shadowNormal = dot(sd.faceN, sourceSample.direction) >= 0.f ? sd.faceN : -sd.faceN;
        const float3 shadowOrigin = computeRayOrigin(sd.posW, shadowNormal);
        supportedAtOtherSurface = traceShadowRay(shadowOrigin, sourceSample.direction, sourceSample.distance);
    }

    // 两个表面都支持时计入双方 M，否则只计入样本来源的 M。
    merged.UCW = supportedAtOtherSurface
        ? allWeight / (merged.selectedtarget * merged.M)
        : allWeight / (merged.selectedtarget * selectedM);

    // local 样本已通过本像素的可见性测试；history 样本复用上面缓存的测试结果。
    const bool visibleAtCurrent = selectedLocal || supportedAtOtherSurface;

    // 与 local 一致：temporal 合并后本像素不可见则清零 UCW、保留 M；后续复用按来源表面的 support 归一化。
    if (!visibleAtCurrent)
        merged.UCW = 0.f;

    temporalReservoirs[index] = merged;
}

void spatialAndFinal(const uint2 pixel, const uint2 frameDim, inout SampleGenerator state)
{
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

    // 第一遍：自身加空间邻居。缓存通过表面匹配的像素，第二遍使用完全相同的一批来源。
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

        // 零权重来源也保留 M，并参与第二遍的 support 检查。
        merged.M += source.M;
        if (source.UCW <= 0.f)
            continue;

        DirectLightSample sourceSample;
        if (!sampleSelectedLight(sd.posW, source.selectedLight, sourceSample))
            continue;

        const float3 contribution = mi.eval(sd, sourceSample.direction, state) * sourceSample.incident;
        const float  target = luminance(contribution);
        const float  weight = source.UCW * target * source.M;
        allWeight += weight;

        if (sampleNext1D(state) * allWeight < weight)
        {
            merged.selectedLight = source.selectedLight;
            merged.selectedtarget = target;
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

    // 第二遍：自身 target 已非零，只追踪一次可见性，并缓存给 final 使用。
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
        if (!sampleSelectedLight(sourceSd.posW, merged.selectedLight, sourceSample))
            continue;

        const float sourceTarget = luminance(sourceMi.eval(sourceSd, sourceSample.direction, state) * sourceSample.incident);
        if (sourceTarget <= 0.f)
            continue;

        const float3 sourceShadowNormal = dot(sourceSd.faceN, sourceSample.direction) >= 0.f ? sourceSd.faceN : -sourceSd.faceN;
        const float3 sourceShadowOrigin = computeRayOrigin(sourceSd.posW, sourceShadowNormal);
        if (traceShadowRay(sourceShadowOrigin, sourceSample.direction, sourceSample.distance))
            visibleM += temporalReservoirs[sourceIndex].M;
    }

    // M 保留全部来源的样本数；UCW 仅用 target 非零且可见该样本的来源 M 归一化。
    merged.UCW = allWeight / merged.selectedtarget / visibleM;

    // 与 local 一致：spatial 合并后本像素不可见则清零 UCW、保留 M；后续复用按来源表面的 support 归一化。
    if (!visibleAtCurrent)
        merged.UCW = 0.f;

    // Final：复用本像素缓存的可见性和贡献，UCW 已归一化，不再除以 M 或 target。
    if (visibleAtCurrent)
        radiance += selectedContribution * merged.UCW;

    reservoirHistory[index] = merged;
    outputImage[pixel] = float4(radiance, 1.f);
}

[shader("raygeneration")]
void raygenMain()
{
    const uint2     pixel = DispatchRaysIndex().xy;
    const uint2     frameDim = DispatchRaysDimensions().xy;
    const uint      seed = uniforms.spatialPass != 0 ? uniforms.sampleSeed ^ kSpatialSeedSalt : uniforms.sampleSeed;
    SampleGenerator state = createPathSampleGenerator(pixel, frameDim.x, seed);

    if (uniforms.spatialPass == 0)
    {
        localAndTemporal(pixel, frameDim, state);
    }
    else
    {
        spatialAndFinal(pixel, frameDim, state);
    }
}
