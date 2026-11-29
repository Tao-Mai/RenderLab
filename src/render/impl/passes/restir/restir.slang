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
    None        = 0,
    Emissive    = 1,
    Analytic    = 2,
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

static const uint kCandidateCount = 5;

ConstantBuffer<PathTracingUniforms> uniforms;
RWStructuredBuffer<Reservoir> reservoirHistory;

Texture2D<PackedHitInfo> vbuffer;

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
    uint lightCount;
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
        const LightData lightData = gScene.getLight(light.lightIndex);
        const LightType type = LightType(lightData.type);
        AnalyticLightSample analytic;
        bool valid;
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
    EnvMapSample environment;
    if (!envMapSampler.sample(light.uv, environment))
        return false;

    sample.direction = environment.dir;
    sample.distance = kMaxLightDistance;
    sample.incident = environment.Le / environment.pdf;

    return true;
}

float3 evalDL<MaterialInstance : IMaterialInstance>(
    const ShadingData sd, const MaterialInstance mi, inout SampleGenerator state)
{ 
    const uint2 pixel = DispatchRaysIndex().xy;
    const uint historyIndex = pixel.x + pixel.y * DispatchRaysDimensions().x;

    Reservoir localHistory = {};
    
    float3 selectedContribution = float3(0.f);
    float weightSum = 0.0f;
    float3 direction = float3(0.f);
    float distance = 0.0f;
    
    for (uint i = 0; i < kCandidateCount; ++i)
    {
        // 选灯
        LightSampleRef light;
        float invSourcePdf;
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
        weightSum += weight;

        if (sampleNext1D(state) * weightSum < weight)
        {
            localHistory.selectedLight = light;
            localHistory.selectedtarget = target;
            
            selectedContribution = contribution;
            direction = dls.direction;
            distance = dls.distance;
        }
    }

    if (localHistory.selectedLight.group == LightGroup::None)
        return float3(0.f);

    const float3 shadowOrigin = computeRayOrigin(
            sd.posW, dot(sd.faceN, direction) >= 0.f ? sd.faceN : -sd.faceN);

    // 不可见则将整个蓄水池权重都设为0，后续无法再选中，support不同会有偏
    // 避免不可见样本一直传播
    if (!traceShadowRay(shadowOrigin, direction, distance)) {
        weightSum = 0.0;
    }

    localHistory.UCW = weightSum / localHistory.selectedtarget / float(localHistory.M);
    
    reservoirHistory[historyIndex] = localHistory;

    return selectedContribution * localHistory.UCW;
}

float3 tracePath(RayDesc ray, HitInfo hit, inout SampleGenerator state)
{
    float3 radiance = float3(0.0);

    EnvMapSampler envMapSampler = {};

    if (!hit.isValid())
    {
        return envMapSampler.eval(ray.Direction);
    }

    const ShadingData sd = loadShadingData(hit, ray.Origin, ray.Direction);
    const StandardMaterialInstance mi = gScene.materials.getMaterialInstance(sd);
    radiance += mi.getProperties(sd).emission;

    radiance += evalDL(sd, mi, state);

    return radiance;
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
    uint2 pixel = DispatchRaysIndex().xy;
    uint2 frameDim = DispatchRaysDimensions().xy;
    SampleGenerator state = createPathSampleGenerator(pixel, frameDim.x, uniforms.sampleSeed);
    
    RayDesc ray = gScene.camera.computeRayPinhole(pixel, frameDim);
    HitInfo hit = HitInfo(vbuffer.Load(int3(pixel, 0)));

    outputImage[pixel] = float4(tracePath(ray, hit, state), 1.0);
}
