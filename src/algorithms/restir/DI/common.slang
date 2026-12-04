#ifndef RENDERLAB_RESTIR_COMMON_SLANG
#define RENDERLAB_RESTIR_COMMON_SLANG

#include "Rendering/Lights/EmissiveLightSamplerHelpers.slang"
#include "Rendering/Lights/EnvMapSampler.slang"
#include "Rendering/Lights/LightHelpers.slang"
#include "Utils/Color/ColorHelpers.slang"
#include "algorithms/shared/shaders/path_tracing_rt.slang"
#include "algorithms/restir/surface_reuse.slang"

enum class LightGroup : uint
{
    None = 0,
    Emissive = 1,
    Analytic = 2,
    Environment = 3,
};

// Structured buffer element; RestirPathTracerPass checks the reflected 32-byte stride.
struct LightSampleRef
{
    LightGroup group;
    uint       lightIndex; // Index within the selected group.
    float2     uv;         // Uniform random coordinates used to replay the sample.
};

struct Reservoir
{
    LightSampleRef Light;
    float          target;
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

#endif
