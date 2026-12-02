#include "algorithms/bdpt/BdptPass.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/graph/RenderPassSettings.h"
#include "render/resources/ShaderLayout.h"

#include <string>
#include <utility>

namespace
{
constexpr char     kTraceShader[]          = "algorithms/bdpt/shaders/bdpt.slang";
constexpr char     kResolveShader[]        = "algorithms/bdpt/shaders/resolve.slang";
constexpr char     kColor[]                = "color";
constexpr char     kCameraRadiance[]       = "cameraRadiance";
constexpr char     kSplats[]               = "splats";
constexpr auto     kOutputFormat           = rhi::Format::RGBA32Float;
constexpr uint32_t kUniformSampleGenerator = 1;
constexpr uint32_t kSplatChannels          = 3;

void validateTraceLayout(rhi::IShaderProgram& program)
{
    CHECK(ShaderLayout(program).storageImageFormat(kCameraRadiance) == kOutputFormat);
}

void validateResolveLayout(rhi::IShaderProgram& program)
{
    CHECK(ShaderLayout(program).storageImageFormat("outputImage") == kOutputFormat);
}
}  // namespace

BdptPass::BdptPass(rhi::ComPtr<rhi::IDevice> device) :
    RenderPass(
        std::move(device),
        {
            .type     = kType,
            .settings = pass_settings::bind<
                &BdptPass::settings,
                &RenderPassOptions::bdpt,
                &BdptPass::drawSettings,
                &BdptPass::optionsChanged>(),
        }
    ),
    tracer(
        *mpDevice,
        {.source = kTraceShader, .validateLayout = validateTraceLayout},
        {{"SAMPLE_GENERATOR_TYPE", std::to_string(kUniformSampleGenerator)}}
    ),
    resolve(*mpDevice, {.source = kResolveShader, .validateLayout = validateResolveLayout})
{
}

bool BdptPass::drawSettings(
    Gui::Widgets& widgets, BdptSettings& editedSettings, const BdptPass&, const PassEditorContext&
)
{
    bool changed = widgets.slider("Max path length", editedSettings.maxPathLength, 1u, BdptSettings::kMaxPathLength);
    widgets.tooltip(
        "Maximum edges in the complete light-to-camera path. 1 shows visible emitters; 2 includes direct lighting."
    );
    changed |= widgets.checkbox("Light tracing", editedSettings.lightTracing);
    widgets.tooltip("Connect light subpaths to the camera. Useful for caustics; included in MIS.");

    return changed;
}

RenderPassReflection BdptPass::reflect(const ResourceCache::DefaultProperties& defaults)
{
    const size_t pixelCount = size_t(defaults.dims.x) * defaults.dims.y;

    RenderPassReflection reflection;
    reflection.addColorOutput(kColor, kOutputFormat);
    reflection.addStorageTexture(kCameraRadiance, kOutputFormat);
    reflection.addBuffer(
        kSplats,
        pixelCount * kSplatChannels,
        sizeof(uint32_t),
        rhi::BufferUsage::UnorderedAccess | rhi::BufferUsage::ShaderResource | rhi::BufferUsage::CopyDestination
    );

    return reflection;
}

void BdptPass::compile(RenderContext*, const CompileData&)
{
    requireRayQuery(*mpDevice);
    requireStorageFormat(*mpDevice, kOutputFormat);
    sampleIndex = 0;
}

void BdptPass::setScene(GpuScene* scene)
{
    sampleIndex = 0;
    mpScene     = scene;
}

void BdptPass::onSceneUpdates(RenderContext*, SceneUpdateFlags) { sampleIndex = 0; }

void BdptPass::execute(RenderContext* context, const RenderData& renderData)
{
    if (consumeOptionsChanged(renderData, optionsChanged))
        sampleIndex = 0;
    if (!prepareSceneOrClear(*context, renderData, {kColor}))
        return;

    auto& commands = *context->commands;
    commands.clearBuffer(renderData.getBuffer(kSplats));

    const auto dims   = renderData.getDefaultTextureDims();
    const auto sphere = mpScene->getBoundingSphere();
    auto*      tlas   = mpScene->prepareRayTracing(commands);

    tracer.addDefines(mpScene->getLightingDefines());
    tracer.dispatch(
        *context,
        *mpScene,
        tlas,
        dims,
        [&](ShaderBinder& var)
        {
            const auto uniforms         = var["uniforms"];
            uniforms["maxPathLength"]   = settings.maxPathLength;
            uniforms["sampleIndex"]     = sampleIndex;
            uniforms["frameDim"]        = dims;
            uniforms["sceneCenter"]     = sphere.center;
            uniforms["sceneRadius"]     = sphere.radius;
            uniforms["lightTracing"]    = uint32_t(settings.lightTracing);
            var[kCameraRadiance]        = renderData.getTexture(kCameraRadiance);
            var[kSplats]                = renderData.getBuffer(kSplats);
        }
    );

    resolve.dispatch(
        *context,
        dims,
        [&](ShaderBinder& var)
        {
            var[kCameraRadiance] = renderData.getTexture(kCameraRadiance);
            var[kSplats]         = renderData.getBuffer(kSplats);
            var["outputImage"]   = renderData.getTexture(kColor);
        }
    );

    ++sampleIndex;
}
