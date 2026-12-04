#include "algorithms/restir/PT/RestirPtPass.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/graph/RenderPassSettings.h"
#include "render/graph/RenderPassStandardFlags.h"
#include "render/resources/ShaderLayout.h"

#include <limits>

namespace
{
constexpr uint32_t              kReservoirStride = 80;
constexpr uint32_t              kRngStride       = 4 * sizeof(uint32_t);
constexpr auto                  kColorFormat     = rhi::Format::RGBA32Float;
constexpr rhi::SubresourceRange kHitRange{.layer = 0, .layerCount = 1, .mip = 0, .mipCount = 1};

void validateReservoir(rhi::IShaderProgram& program)
{
    CHECK(ShaderLayout(program).typeStride("PathReservoir") == kReservoirStride);
}

RayTracingProgram::Desc programDesc(const char* source)
{
    return {
        .source                  = source,
        .maxRecursion            = 1,
        .maxRayPayloadSize       = 4 * sizeof(uint32_t),
        .maxAttributeSizeInBytes = SceneAccelerationStructures::kTriangleAttributeSize,
        .validateLayout          = validateReservoir
    };
}
}  // namespace

RestirPtPass::RestirPtPass(rhi::ComPtr<rhi::IDevice> targetDevice) :
    RenderPass(
        std::move(targetDevice),
        {.type = "RestirPT",
         .settings =
             pass_settings::bind<&RestirPtPass::settings, &RestirPtPass::drawSettings, &RestirPtPass::optionsChanged>(
                 "restirPT"
             )}
    ),
    localProgram(*device, programDesc("algorithms/restir/PT/local.slang"), {{"SAMPLE_GENERATOR_TYPE", "1"}}),
    temporalProgram(*device, programDesc("algorithms/restir/PT/temporal.slang"), {{"SAMPLE_GENERATOR_TYPE", "1"}}),
    spatialProgram(*device, programDesc("algorithms/restir/PT/spatial.slang"), {{"SAMPLE_GENERATOR_TYPE", "1"}})
{
}

bool RestirPtPass::drawSettings(
    Gui::Widgets& ui, RestirPtSettings& edited, const RestirPtPass&
)
{
    bool changed = ui.slider("Max indirect bounces", edited.maxBounces, 0u, RestirPtSettings::kMaxBounces);
    changed |= ui.slider("Min reconnection roughness", edited.minRoughness, 0.f, 1.f, nullptr, true);
    changed |=
        ui.drag("Min reconnection distance", edited.minDistance, 0.01f, 0.f, std::numeric_limits<float>::max(), "%.3f");
    changed |= ui.checkbox("Temporal reuse", edited.temporalReuse);
    changed |= ui.checkbox("Spatial reuse", edited.spatialReuse);
    changed |= ui.checkbox("Indirect only", edited.indirectOnly);

    return changed;
}

RenderPassReflection RestirPtPass::reflect(const ResourceCache::DefaultProperties& defaults)
{
    const size_t         pixels = size_t(defaults.dims.x) * defaults.dims.y;
    RenderPassReflection result;
    result.addTextureInput("vbuffer", rhi::Format::Undefined, rhi::TextureUsage::CopySource);
    result.addTextureInput("directColor", kColorFormat);
    result.addColorOutput("color", kColorFormat);
    result.addBuffer("temporalReservoirs", pixels, kReservoirStride);
    result.addBuffer("localRngStates", pixels, kRngStride);
    result.addBuffer("history", pixels, kReservoirStride);

    return result;
}

void RestirPtPass::compile(RenderContext*, const CompileData& data)
{
    auto desc         = data.getTextureDesc("vbuffer");
    desc.usage        = rhi::TextureUsage::ShaderResource | rhi::TextureUsage::CopyDestination;
    desc.defaultState = rhi::ResourceState::ShaderResource;
    data.addInternalTexture("previousVbuffer", desc);
    requireStorageFormat(*device, kColorFormat);
    sampleIndex = 0;
}

void RestirPtPass::setScene(GpuScene* nextScene)
{
    scene       = nextScene;
    sampleIndex = 0;
}

void RestirPtPass::onSceneUpdates(RenderContext*, SceneUpdateFlags updates)
{
    if ((updates & kSceneShadingUpdates) != SceneUpdateFlags::None)
        sampleIndex = 0;
}

void RestirPtPass::execute(RenderContext* context, const RenderData& data)
{
    consumeOptionsChanged(data, optionsChanged);
    if (data.getRefreshFlags() != RenderPassRefreshFlags::None)
        sampleIndex = 0;

    if (!prepareSceneOrClear(*context, data, {"color"}))
        return;

    auto&      commands = *context->commands;
    auto*      hit      = data.getTexture("vbuffer");
    auto*      previous = data.getTexture("previousVbuffer");
    const auto dims     = data.getDefaultTextureDims();
    const auto defines  = scene->getLightingDefines();
    localProgram.addDefines(defines);
    temporalProgram.addDefines(defines);
    spatialProgram.addDefines(defines);

    const auto bindReconnection = [&](ShaderBinder& var)
    {
        var["uniforms"]["reconnection"]["minRoughness"] = settings.minRoughness;
        var["uniforms"]["reconnection"]["minDistance"]  = settings.minDistance;
    };

    localProgram.dispatch(
        *context,
        *scene,
        dims,
        [&](ShaderBinder& var)
        {
            bindReconnection(var);
            var["uniforms"]["sampleIndex"] = sampleIndex;
            var["uniforms"]["maxBounces"]  = settings.maxBounces;
            var["vbuffer"]                 = hit;
            var.bindBuffers(data, {"localRngStates", "temporalReservoirs"});
        }
    );

    if (settings.temporalReuse && sampleIndex > 0 && settings.maxBounces > 0)
    {
        commands.globalBarrier();
        temporalProgram.dispatch(
            *context,
            *scene,
            dims,
            [&](ShaderBinder& var)
            {
                bindReconnection(var);
                var["vbuffer"]         = hit;
                var["previousVbuffer"] = previous;
                var.bindBuffers(data, {"localRngStates", "history", "temporalReservoirs"});
            }
        );
    }

    commands.globalBarrier();
    spatialProgram.dispatch(
        *context,
        *scene,
        dims,
        [&](ShaderBinder& var)
        {
            bindReconnection(var);
            var["uniforms"]["sampleIndex"]  = sampleIndex;
            var["uniforms"]["spatialReuse"] = uint32_t(settings.spatialReuse);
            var["uniforms"]["indirectOnly"] = uint32_t(settings.indirectOnly);
            var["vbuffer"]                  = hit;
            var["directColor"]              = data.getTexture("directColor");
            var["outputImage"]              = data.getTexture("color");
            var.bindBuffers(data, {"temporalReservoirs", "history"});
        }
    );

    commands.copyTexture(previous, kHitRange, {}, hit, kHitRange, {}, hit->getDesc().size);
    ++sampleIndex;
}
