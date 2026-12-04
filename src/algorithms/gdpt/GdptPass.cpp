#include "algorithms/gdpt/GdptPass.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/graph/RenderPassSettings.h"
#include "render/resources/ShaderLayout.h"

#include <initializer_list>
#include <utility>

namespace
{
constexpr auto                               kFormat        = rhi::Format::RGBA32Float;
constexpr uint32_t                           kSampleStride  = 18 * sizeof(float);
constexpr char                               kPathSamples[] = "pathSamples";
constexpr std::initializer_list<const char*> kOutputs       = {"primal", "gradientX", "gradientY", "direct"};

void validateSampleLayout(rhi::IShaderProgram& program)
{
    CHECK(ShaderLayout(program).typeStride("GradientPathSample") == kSampleStride);
}
}  // namespace

GdptPass::GdptPass(rhi::ComPtr<rhi::IDevice> targetDevice) :
    RenderPass(
        std::move(targetDevice),
        {
            .type     = kType,
            .settings = pass_settings::bind<
                &GdptPass::settings,
                &GdptPass::drawSettings,
                &GdptPass::onSettingsChanged>("gdpt"),
        }
    ),
    sampleProgram(
        *device,
        {.source = "algorithms/gdpt/shaders/sample.slang", .validateLayout = validateSampleLayout},
        {{"SAMPLE_GENERATOR_TYPE", "1"}}
    ),
    resolveProgram(*device, {.source = "algorithms/gdpt/shaders/resolve.slang"})
{
}

bool GdptPass::drawSettings(
    Gui::Widgets& widgets, GdptSettings& edited, const GdptPass&
)
{
    bool changed = widgets.checkbox("Accumulate samples", edited.accumulate);
    changed |= widgets.slider("Max bounces", edited.maxBounces, 0u, GdptSettings::kMaxBounces);
    changed |= widgets.slider("Samples per frame", edited.samplesPerFrame, 1u, GdptSettings::kMaxSamplesPerFrame);
    changed |= widgets.slider("Roughness threshold", edited.roughnessThreshold, 0.0f, 1.0f);
    widgets.tooltip("This threshold classifies rough surfaces for path reconnection.");

    return changed;
}

void GdptPass::onSettingsChanged(const GdptSettings& previous)
{
    if (settings.accumulate != previous.accumulate || settings.maxBounces != previous.maxBounces ||
        settings.roughnessThreshold != previous.roughnessThreshold)
        sampleCount = 0;
}

RenderPassReflection GdptPass::reflect(const ResourceCache::DefaultProperties& defaults)
{
    RenderPassReflection reflection;
    for (const auto* output : kOutputs)
        reflection.addColorOutput(output, kFormat);
    reflection.addBuffer(kPathSamples, size_t(defaults.dims.x) * defaults.dims.y, kSampleStride);

    return reflection;
}

void GdptPass::compile(RenderContext*, const CompileData&)
{
    requireRayQuery(*device);
    requireStorageFormat(*device, kFormat, true);
    sampleCount = 0;
}

void GdptPass::setScene(GpuScene* nextScene)
{
    scene       = nextScene;
    sampleCount = 0;
}

void GdptPass::onSceneUpdates(RenderContext*, SceneUpdateFlags) { sampleCount = 0; }

void GdptPass::execute(RenderContext* context, const RenderData& data)
{
    if (!prepareSceneOrClear(*context, data, kOutputs))
        return;

    auto*          tlas            = scene->prepareRayTracing(*context->commands);
    const auto     dims            = data.getDefaultTextureDims();
    auto*          pathSamples     = data.getBuffer(kPathSamples);
    const uint64_t nextSampleCount = sampleCount + settings.samplesPerFrame;
    const float    batchWeight     = settings.accumulate ? float(double(settings.samplesPerFrame) / double(nextSampleCount)) : 1.0f;

    sampleProgram.addDefines(scene->getLightingDefines());
    sampleProgram.dispatch(
        *context,
        *scene,
        tlas,
        dims,
        [&](ShaderBinder& var)
        {
            const auto params            = var["params"];
            params["frameDim"]            = dims;
            params["maxBounces"]          = settings.maxBounces;
            params["sampleIndex"]         = uint32_t(sampleCount);
            params["sampleCount"]         = settings.samplesPerFrame;
            params["roughnessThreshold"] = settings.roughnessThreshold;
            var[kPathSamples]             = pathSamples;
        }
    );

    resolveProgram.dispatch(
        *context,
        dims,
        [&](ShaderBinder& var)
        {
            const auto params     = var["params"];
            params["frameDim"]    = dims;
            params["batchScale"]  = 1.0f / float(settings.samplesPerFrame);
            params["batchWeight"] = batchWeight;
            var[kPathSamples]     = pathSamples;
            var.bindTextures(data, kOutputs);
        }
    );

    sampleCount = nextSampleCount;
}
