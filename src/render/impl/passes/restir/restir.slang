#include "Rendering/Lights/EmissiveLightSamplerHelpers.slang"
#include "Rendering/Lights/EnvMapSampler.slang"
#include "Rendering/Lights/LightHelpers.slang"
#include "Utils/Color/ColorHelpers.slang"
#include "passes/shared/path_tracing.slang"

struct PathTracingUniforms
{
    uint sampleSeed;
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
    float          weight; // local计算时是weight sum
    uint           M;
    uint           padding;
};

struct DirectLightSample
{
    float3 direction;
    float  distance;
    float3 incident; // Incident radiance divided by the within-light PDF.
};

static const uint kCandidateCount = 5;
static const uint kMaxHistoryLength = 20;

ConstantBuffer<PathTracingUniforms> uniforms;
RWStructuredBuffer<Reservoir>       reservoirHistory;
StructuredBuffer<Reservoir>         previousReservoirs;

Texture2D<PackedHitInfo> vbuffer;
Texture2D<PackedHitInfo> previousVbuffer;

[format("rgba32f")]
RWTexture2D<float4> outputImage;

// The proposal is uniform over active groups, then over lights within the selected group.
bool selectLight(inout SampleGenerator state, out LightSampleRef light, out float invSourcePdf)
{
    const uint emissiveCount = USE_EMISSIVE_LIGHTS != 0 ? gScene.lightCollection.getTriangleCount() : 0u;
    const uint analyticCount = USE_ANALYTIC_LIGHTS != 0 ? gScene.getLightCount() : 0u;
    const uint emissiveGroups = uint(emissiveCount > 0);
    const uint analyticGroups = uint(analyticCount > 0);
    const uint groupCount = emissiveGroups + analyticGroups + uint(HAS_ENV);
    if (groupCount == 0)
    {
        light = {};
        invSourcePdf = 0.f;

        return false;
    }

    const uint groupIndex = min(uint(sampleNext1D(state) * groupCount), groupCount - 1u);
    uint       lightCount;
    if (groupIndex < emissiveGroups)
    {
        light.group = LightGroup::Emissive;
        lightCount = emissiveCount;
    }
    else if (groupIndex < emissiveGroups + analyticGroups)
    {
        light.group = LightGroup::Analytic;
        lightCount = analyticCount;
    }
    else
    {
        light.group = LightGroup::Environment;
        lightCount = 1u;
    }

    light.lightIndex = min(uint(sampleNext1D(state) * lightCount), lightCount - 1u);
    light.uv = sampleNext2D(state);
    invSourcePdf = float(groupCount) * float(lightCount);

    return true;
}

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
    inout SampleGenerator       state
)
{
    const Reservoir kEmptyReservoir = {};

    static const uint  kSearchCount = 9;
    static const float kSearchRadius = 4.f;
    static const float kNormalThreshold = 0.5f;
    static const float kDepthThreshold = 0.1f;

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

        return previousReservoirs[previousIndex];
    }

    return kEmptyReservoir;
}

Reservoir evalDL<MaterialInstance : IMaterialInstance>(const ShadingData sd, const MaterialInstance mi, inout SampleGenerator state)
{
    const uint2 pixel = DispatchRaysIndex().xy;
    const uint  historyIndex = pixel.x + pixel.y * DispatchRaysDimensions().x;

    Reservoir localHistory = {};

    float3 direction = float3(0.f);
    float  distance = 0.0f;

    for (uint i = 0; i < kCandidateCount; ++i)
    {
        // 选灯
        LightSampleRef light;
        float          invSourcePdf;
        if (!selectLight(state, light, invSourcePdf))
            break;

        ++localHistory.M;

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
        localHistory.weight += weight;

        if (sampleNext1D(state) * localHistory.weight < weight)
        {
            localHistory.selectedLight = light;
            localHistory.selectedtarget = target;

            direction = dls.direction;
            distance = dls.distance;
        }
    }

    if (localHistory.selectedLight.group == LightGroup::None)
        return localHistory;

    const float3 shadowOrigin = computeRayOrigin(sd.posW, dot(sd.faceN, direction) >= 0.f ? sd.faceN : -sd.faceN);

    // 不可见则将整个蓄水池权重都设为0，后续无法再选中，support不同会有偏
    // 避免不可见样本一直传播
    if (!traceShadowRay(shadowOrigin, direction, distance))
    {
        localHistory.weight = 0.0;
    }

    return localHistory;
}

Reservoir mergeReservoir<MaterialInstance : IMaterialInstance>(
    const ShadingData sd,
    const MaterialInstance mi,
    Reservoir history,
    const Reservoir local,
    inout SampleGenerator state
)
{
    Reservoir merge = {};

    // RTXDI 在合并前限制历史 M；这里保存累计权重，需同比缩放以保持归一化权重不变。
    const uint historyM = history.M;
    const uint historyLimit = kMaxHistoryLength * local.M;
    if (historyM > historyLimit)
    {
        history.M = historyLimit;
        history.weight *= float(history.M) / float(historyM);
    }

    // 重新评估历史target
    float historyNewTarget = 0.f;
    if (history.weight > 0.f)
    {
        DirectLightSample dls;
        if (sampleSelectedLight(sd.posW, history.selectedLight, dls))
            historyNewTarget = luminance(mi.eval(sd, dls.direction, state) * dls.incident);
    }

    // 将历史累计权重换算到当前着色点，再与本帧候选合并。
    const float historyNewWeight = history.selectedtarget > 0.f
        ? history.weight * historyNewTarget / history.selectedtarget : 0.f;

    merge.weight = local.weight + historyNewWeight;
    merge.M = history.M + local.M;

    if (merge.weight > 0.f)
    {
        if (sampleNext1D(state) * merge.weight < local.weight)
        {
            merge.selectedLight = local.selectedLight;
            merge.selectedtarget = local.selectedtarget;
        }
        else
        {
            merge.selectedLight = history.selectedLight;
            merge.selectedtarget = historyNewTarget;
        }
    }

    return merge;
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

[shader("raygeneration")]
void raygenMain()
{
    uint2           pixel = DispatchRaysIndex().xy;
    uint2           frameDim = DispatchRaysDimensions().xy;
    SampleGenerator state = createPathSampleGenerator(pixel, frameDim.x, uniforms.sampleSeed);

    RayDesc ray = gScene.camera.computeRayPinhole(pixel, frameDim).toRayDesc();
    HitInfo hit = HitInfo(vbuffer.Load(int3(pixel, 0)));

    float3    radiance = float3(0.0);
    Reservoir local = {};

    if (!hit.isValid())
    {
        EnvMapSampler envMapSampler = {};
        radiance = envMapSampler.eval(ray.Direction);
    }
    else
    {
        const ShadingData              sd = loadShadingData(hit, ray.Origin, ray.Direction);
        const StandardMaterialInstance mi = gScene.materials.getMaterialInstance(sd);
        radiance += mi.getProperties(sd).emission;

        local = evalDL(sd, mi, state);

        const Reservoir history = getHistoryReservoir(previousReservoirs, previousVbuffer, hit, sd.frame.N, frameDim, state);

        // 时域合并
        local = mergeReservoir(sd, mi, history, local, state);

        // evaluate light 并且有 visibility
        if (local.weight > 0.f)
        {
            DirectLightSample dls;
            if (sampleSelectedLight(sd.posW, local.selectedLight, dls))
            {
                const float3 shadowOrigin = computeRayOrigin(sd.posW, dot(sd.faceN, dls.direction) >= 0.f ? sd.faceN : -sd.faceN);
                if (traceShadowRay(shadowOrigin, dls.direction, dls.distance))
                {
                    const float3 contribution = mi.eval(sd, dls.direction, state) * dls.incident;
                    const float weight = local.weight / float(local.M) / local.selectedtarget;
                    radiance += contribution * weight;
                }
                else
                {
                    // 与初始采样一致，阻止不可见样本继续传播。
                    local.weight = 0.f;
                }
            }
        }
    }

    const uint historyIndex = pixel.x + pixel.y * frameDim.x;
    reservoirHistory[historyIndex] = local;
    outputImage[pixel] = float4(radiance, 1.0);
}
