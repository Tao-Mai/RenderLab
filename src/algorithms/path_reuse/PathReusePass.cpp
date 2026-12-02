#include "algorithms/path_reuse/PathReusePass.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/graph/RenderPassSettings.h"
#include "render/resources/ShaderLayout.h"

#include <string>
#include <utility>

namespace
{
constexpr char     kTraceShader[]          = "algorithms/path_reuse/shaders/trace_paths.slang";
constexpr char     kReuseShader[]          = "algorithms/path_reuse/shaders/reuse_paths.slang";
constexpr char     kVBuffer[]              = "vbuffer";
constexpr char     kColor[]                = "color";
constexpr char     kLocalRadiance[]        = "localRadiance";
constexpr char     kPathSamples[]          = "pathSamples";
constexpr char     kLightSamples[]         = "lightSamples";
constexpr auto     kOutputFormat           = rhi::Format::RGBA32Float;
constexpr uint32_t kPathSampleStride       = 64;
constexpr uint32_t kLightSampleStride      = 32;
constexpr uint32_t kUniformSampleGenerator = 1;

void validateSampleLayout(const ShaderLayout& layout)
{
    CHECK(layout.typeStride("PathReuseSample") == kPathSampleStride);
    CHECK(layout.typeStride("ReuseLightSample") == kLightSampleStride);
}

void validateTraceLayout(rhi::IShaderProgram& program)
{
    const ShaderLayout layout(program);
    validateSampleLayout(layout);
    CHECK(layout.storageImageFormat(kLocalRadiance) == kOutputFormat);
}

void validateReuseLayout(rhi::IShaderProgram& program)
{
    const ShaderLayout layout(program);
    validateSampleLayout(layout);
    CHECK(layout.storageImageFormat("outputImage") == kOutputFormat);
}

ShaderDefines baseDefines()
{
    return {
        {"SAMPLE_GENERATOR_TYPE", std::to_string(kUniformSampleGenerator)},
        {"PATH_REUSE_GROUP_SIZE", std::to_string(PathReuseSettings::kGroupSize)},
        {"PATH_REUSE_TILE_SIDE", std::to_string(PathReuseSettings::kTileSide)},
    };
}
}  // namespace

PathReusePass::PathReusePass(rhi::ComPtr<rhi::IDevice> device) :
    RenderPass(
        std::move(device),
        {
            .type     = kType,
            .settings = pass_settings::bind<
                &PathReusePass::settings,
                &RenderPassOptions::pathReuse,
                &PathReusePass::drawSettings,
                &PathReusePass::onSettingsChanged>(),
        }
    ),
    traceProgram(*mpDevice, {.source = kTraceShader, .validateLayout = validateTraceLayout}, baseDefines()),
    reuseProgram(*mpDevice, {.source = kReuseShader, .validateLayout = validateReuseLayout}, baseDefines())
{
}

bool PathReusePass::drawSettings(
    Gui::Widgets& widgets, PathReuseSettings& editedSettings, const PathReusePass&, const PassEditorContext&
)
{
    bool changed = widgets.slider("Max bounces", editedSettings.maxBounces, 0u, PathReuseSettings::kMaxBounces);
    widgets.tooltip("Maximum indirect bounces. 0 gives direct illumination only.");
    changed |= widgets.checkbox("Reuse paths", editedSettings.reusePaths);
    widgets.tooltip("Combine 16 paths using balance MIS. Disable for an independent path tracing baseline.");
    changed |= widgets.dropdown("Grouping", editedSettings.grouping, {"Tiles", "N-rooks"});
    changed |= widgets.checkbox("Shift groups", editedSettings.shiftGroups);
    changed |=
        widgets.slider("Secondary light samples", editedSettings.lightSamples, 1u, PathReuseSettings::kMaxLightSamples);
    widgets.tooltip("Reuse these light samples and their visibility at the second vertex.");

    return changed;
}

void PathReusePass::onSettingsChanged(const PathReuseSettings& previous)
{
    optionsChanged = true;
    if (settings.lightSamples != previous.lightSamples)
        requestRecompile();
}

RenderPassReflection PathReusePass::reflect(const ResourceCache::DefaultProperties& defaults)
{
    const size_t pixelCount = size_t(defaults.dims.x) * defaults.dims.y;

    RenderPassReflection reflection;
    reflection.addTextureInput(kVBuffer);
    reflection.addColorOutput(kColor, kOutputFormat);
    reflection.addStorageTexture(kLocalRadiance, kOutputFormat);
    reflection.addBuffer(kPathSamples, pixelCount, kPathSampleStride);
    reflection.addBuffer(kLightSamples, pixelCount * settings.lightSamples, kLightSampleStride);

    return reflection;
}

void PathReusePass::compile(RenderContext*, const CompileData&)
{
    requireRayQuery(*mpDevice);
    requireStorageFormat(*mpDevice, kOutputFormat);
    sampleIndex = 0;
}

void PathReusePass::setScene(GpuScene* scene)
{
    mpScene     = scene;
    sampleIndex = 0;
}

void PathReusePass::onSceneUpdates(RenderContext*, SceneUpdateFlags) { sampleIndex = 0; }

void PathReusePass::execute(RenderContext* context, const RenderData& renderData)
{
    if (consumeOptionsChanged(renderData, optionsChanged))
        sampleIndex = 0;
    if (!prepareSceneOrClear(*context, renderData, {kColor}))
        return;

    const auto       dims            = renderData.getDefaultTextureDims();
    const uint32_t   groupSize       = settings.reusePaths && settings.maxBounces > 0 ? PathReuseSettings::kGroupSize : 1u;
    const bool       useNRooks       = settings.grouping == PathReuseGrouping::NRooks;
    const uint32_t   tileSide        = groupSize == 1 ? 1 : (useNRooks ? groupSize : PathReuseSettings::kTileSide);
    const glm::uvec2 tileOffset{settings.shiftGroups ? sampleIndex % tileSide : 0u};
    const auto       lightingDefines = mpScene->getLightingDefines();
    auto*            tlas            = mpScene->prepareRayTracing(*context->commands);
    auto*            output          = renderData.getTexture(kColor);

    const auto bindCommon = [&](ShaderBinder& var)
    {
        const auto uniforms          = var["uniforms"];
        uniforms["maxBounces"]       = settings.maxBounces;
        uniforms["sampleIndex"]      = sampleIndex;
        uniforms["frameDim"]         = dims;
        uniforms["lightSampleCount"] = settings.lightSamples;
        uniforms["groupSize"]        = groupSize;
        uniforms["useNRooks"]        = uint32_t(useNRooks);
        uniforms["tileOffset"]       = tileOffset;
        var[kVBuffer]                = renderData.getTexture(kVBuffer);
        var[kLocalRadiance]          = groupSize == 1 ? output : renderData.getTexture(kLocalRadiance);
        var.bindBuffers(renderData, {kPathSamples, kLightSamples});
    };

    traceProgram.addDefines(lightingDefines);
    traceProgram.dispatch(*context, *mpScene, tlas, dims, bindCommon);

    if (groupSize > 1)
    {
        const rhi::Extent3D groups{
            (dims.x + tileOffset.x + tileSide - 1) / tileSide,
            (dims.y + tileOffset.y + tileSide - 1) / tileSide,
            useNRooks ? groupSize : 1u,
        };
        reuseProgram.addDefines(lightingDefines);
        reuseProgram.dispatchGroups(
            *context,
            *mpScene,
            tlas,
            groups,
            [&](ShaderBinder& var)
            {
                bindCommon(var);
                var["outputImage"] = output;
            }
        );
    }

    ++sampleIndex;
}
