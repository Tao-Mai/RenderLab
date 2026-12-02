#include "algorithms/minimal/MinimalPathTracerPass.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/graph/RenderPassSettings.h"
#include "render/resources/ShaderLayout.h"

#include <string>
#include <utility>

namespace
{
constexpr char     kShaderFile[]           = "algorithms/minimal/shaders/minimal_path_tracer.slang";
constexpr char     kVBuffer[]              = "vbuffer";
constexpr char     kColor[]                = "color";
constexpr char     kOutputImage[]          = "outputImage";
constexpr auto     kOutputFormat           = rhi::Format::RGBA32Float;
constexpr uint32_t kMaxRayPayloadSize      = 4 * sizeof(uint32_t);
constexpr uint32_t kMaxRayRecursion        = 1;
constexpr uint32_t kUniformSampleGenerator = 1;

void validateShaderLayout(rhi::IShaderProgram& program)
{
    CHECK(ShaderLayout(program).storageImageFormat(kOutputImage) == kOutputFormat);
}
}  // namespace

MinimalPathTracerPass::MinimalPathTracerPass(rhi::ComPtr<rhi::IDevice> device) :
    RenderPass(
        std::move(device),
        {
            .type     = kType,
            .settings = pass_settings::bind<
                &MinimalPathTracerPass::settings,
                &RenderPassOptions::pathTracer,
                &MinimalPathTracerPass::drawSettings,
                &MinimalPathTracerPass::optionsChanged>(),
        }
    )
{
    settings.validate();
}

bool MinimalPathTracerPass::drawSettings(
    Gui::Widgets& widgets, MinimalPathTracerSettings& editedSettings, const MinimalPathTracerPass&, const PassEditorContext&
)
{
    constexpr uint32_t kMaxBouncesInEditor = 20;

    const bool changed = widgets.slider("Max bounces", editedSettings.maxBounces, 0u, kMaxBouncesInEditor);
    widgets.tooltip("Maximum indirect bounces. 0 gives direct illumination only.");

    return changed;
}

RenderPassReflection MinimalPathTracerPass::reflect(const ResourceCache::DefaultProperties&)
{
    RenderPassReflection reflection;
    reflection.addTextureInput(kVBuffer);
    reflection.addColorOutput(kColor, kOutputFormat);

    return reflection;
}

void MinimalPathTracerPass::compile(RenderContext*, const CompileData&)
{
    requireStorageFormat(*mpDevice, kOutputFormat);
}

void MinimalPathTracerPass::setScene(GpuScene* scene)
{
    tracer.reset();
    sampleIndex = 0;
    mpScene     = scene;
    if (!mpScene)
        return;

    RayTracingProgram::Desc desc{
        .source                  = kShaderFile,
        .maxRecursion            = kMaxRayRecursion,
        .maxRayPayloadSize       = kMaxRayPayloadSize,
        .maxAttributeSizeInBytes = SceneAccelerationStructures::kTriangleAttributeSize,
        .validateLayout          = validateShaderLayout,
    };
    tracer.emplace(*mpDevice, std::move(desc), ShaderDefines{{"SAMPLE_GENERATOR_TYPE", std::to_string(kUniformSampleGenerator)}});
}

void MinimalPathTracerPass::execute(RenderContext* context, const RenderData& renderData)
{
    consumeOptionsChanged(renderData, optionsChanged);
    if (!prepareSceneOrClear(*context, renderData, {kColor}))
        return;

    tracer->addDefines(mpScene->getLightingDefines());
    tracer->dispatch(
        *context,
        *mpScene,
        renderData.getDefaultTextureDims(),
        [&](ShaderBinder& var)
        {
            var["uniforms"]["maxBounces"]  = settings.maxBounces;
            var["uniforms"]["sampleIndex"] = sampleIndex;
            var[kVBuffer]                  = renderData.getTexture(kVBuffer);
            var[kOutputImage]              = renderData.getTexture(kColor);
        }
    );
    ++sampleIndex;
}
