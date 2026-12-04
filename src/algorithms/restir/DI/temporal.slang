#include "algorithms/restir/DI/common.slang"

// Initial light-candidate budgets from Falcor RTXDI::Options.
static const uint  kLocalLightCandidateCount = 24;
static const uint  kInfiniteLightCandidateCount = 8;
static const uint  kEnvLightCandidateCount = 8;
static const uint  kMaxHistoryLength = 20;

struct TemporalUniforms
{
    uint sampleSeed;
    uint localAnalyticLightCount;
};

ConstantBuffer<TemporalUniforms> uniforms;
Texture2D<PackedHitInfo>      vbuffer;
Texture2D<PackedHitInfo>      previousVbuffer;
StructuredBuffer<Reservoir>   previousReservoirs;
RWStructuredBuffer<Reservoir> temporalReservoirs;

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

        // 灯内采样
        DirectLightSample dls;
        if (!sampleSelectedLight(sd.posW, light, dls))
            continue;

        const float3 contribution = mi.eval(sd, dls.direction, state) * dls.incident;

        if (!any(contribution > 0.f))
            continue;

        // 添加到蓄水池，并筛�?
        const float target = luminance(contribution);
        const float weight = target * invSourcePdf;
        local.UCW += weight;

        if (sampleNext1D(state) * local.UCW < weight)
        {
            local.Light = light;
            local.target = target;

            direction = dls.direction;
            distance = dls.distance;
        }
    }

    // 每个着色点为时空复用提供一个初始估计，即使该估计的权重为零�?
    local.M = 1u;
    if (local.Light.group == LightGroup::None)
        return local;

    local.UCW /= candidateCount * local.target;

    const float3 shadowOrigin = computeRayOrigin(sd.posW, dot(sd.faceN, direction) >= 0.f ? sd.faceN : -sd.faceN);

    // 不可见则将整个蓄水池权重都设�?，后续无法再选中，support不同会有�?
    // 避免不可见样本一直传�?
    if (!traceShadowRay(shadowOrigin, direction, distance))
    {
        local.UCW = 0.0;
    }

    return local;
}

[shader("raygeneration")]
void raygenMain()
{
    const uint2     pixel = DispatchRaysIndex().xy;
    const uint2     frameDim = DispatchRaysDimensions().xy;
    SampleGenerator state = createPathSampleGenerator(pixel, frameDim.x, uniforms.sampleSeed);

    const uint    index = pixel.x + pixel.y * frameDim.x;
    const HitInfo hit = HitInfo(vbuffer.Load(int3(pixel, 0)));
    Reservoir     merged = {};

    if (!hit.isValid())
    {
        temporalReservoirs[index] = merged;

        return;
    }

    // 当前表面与初始候选�?
    const RayDesc                  ray = gScene.camera.computeRayPinhole(pixel, frameDim).toRayDesc();
    const ShadingData              sd = loadShadingData(hit, ray.Origin, ray.Direction);
    const StandardMaterialInstance mi = gScene.materials.getMaterialInstance(sd);
    const Reservoir                local = evalDL(sd, mi, state);

    // 匹配历史表面，截断历史样本数�?
    HitInfo   historyHit;
    uint historyIndex;
    Reservoir history = {};
    if (findHistorySurface(previousVbuffer, hit, sd.frame.N, frameDim, historyIndex, historyHit, state))
        history = previousReservoirs[historyIndex];

    history.M = min(history.M, kMaxHistoryLength * local.M);
    merged.M = local.M + history.M;

    // 在当前表面重新评估历史样本的 target�?
    float             historyTarget = 0.f;
    DirectLightSample historySample = {};
    if (history.UCW > 0.f && sampleSelectedLight(sd.posW, history.Light, historySample))
        historyTarget = luminance(mi.eval(sd, historySample.direction, state) * historySample.incident);

    const float historyWeight = history.M * historyTarget * history.UCW;
    const float localWeight = local.M * local.target * local.UCW;
    const float allWeight = historyWeight + localWeight;

    if (allWeight <= 0.f)
    {
        temporalReservoirs[index] = merged;

        return;
    }

    // 按权重选择样本，再检查它在另一表面�?support�?
    const bool selectedLocal = sampleNext1D(state) * allWeight < localWeight;
    const uint selectedM = selectedLocal ? local.M : history.M;
    merged.Light = selectedLocal ? local.Light : history.Light;
    merged.target = selectedLocal ? local.target : historyTarget;

    bool supportedAtOtherSurface = false;
    if (selectedLocal)
    {
        if (history.M > 0)
        {
            // 几何、材质或光源变化会清空历史；有效历史只需恢复上一帧观察方向�?
            const TriangleHit historyTriangle = historyHit.getTriangleHit();
            const VertexData  historyVertex = gScene.getVertexData(historyTriangle);
            const ShadingData historySd = gScene.materials.prepareShadingData(
                historyVertex, gScene.getMaterialID(historyTriangle.instanceID),
                normalize(gScene.camera.data.prevPosW - historyVertex.posW)
            );
            const StandardMaterialInstance historyMi = gScene.materials.getMaterialInstance(historySd);

            DirectLightSample historySample;
            if (sampleSelectedLight(historySd.posW, local.Light, historySample))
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
    else if (historyTarget > 0.f)
    {
        const float3 shadowNormal = dot(sd.faceN, historySample.direction) >= 0.f ? sd.faceN : -sd.faceN;
        const float3 shadowOrigin = computeRayOrigin(sd.posW, shadowNormal);
        supportedAtOtherSurface = traceShadowRay(shadowOrigin, historySample.direction, historySample.distance);
    }

    // 两个表面都支持时计入双方 M，否则只计入样本来源�?M�?
    merged.UCW = supportedAtOtherSurface
        ? allWeight / (merged.target * merged.M)
        : allWeight / (merged.target * selectedM);

    // local 样本已通过本像素的可见性测试；history 样本复用上面缓存的测试结果�?
    const bool visibleAtCurrent = selectedLocal || supportedAtOtherSurface;

    // �?local 一致：temporal 合并后本像素不可见则清零 UCW、保�?M；后续复用按来源表面�?support 归一化�?
    if (!visibleAtCurrent)
        merged.UCW = 0.f;

    temporalReservoirs[index] = merged;
}
