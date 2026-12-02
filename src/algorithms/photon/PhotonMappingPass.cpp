#include "algorithms/photon/PhotonMappingPass.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/graph/RenderPassSettings.h"
#include "render/resources/ShaderLayout.h"

#include <algorithm>
#include <bit>
#include <string>
#include <utility>

namespace
{
constexpr char     kEmitShader[]           = "algorithms/photon/shaders/photon_emit.slang";
constexpr char     kGatherShader[]         = "algorithms/photon/shaders/photon_gather.slang";
constexpr char     kColor[]                = "color";
constexpr char     kPhotons[]              = "photons";
constexpr char     kHashHeads[]            = "hashHeads";
constexpr auto     kOutputFormat           = rhi::Format::RGBA32Float;
constexpr uint32_t kPhotonStride           = 64;
constexpr uint32_t kMaxRayPayloadSize      = 4 * sizeof(uint32_t);
constexpr uint32_t kUniformSampleGenerator = 1;

uint32_t photonCapacity(const PhotonMappingSettings& settings)
{
    return std::max(1u, settings.photonsPerFrame * (settings.maxPathLength - 2u));
}

void validatePhotonLayout(rhi::IShaderProgram& program)
{
    CHECK(ShaderLayout(program).typeStride("Photon") == kPhotonStride);
}

void validateGatherLayout(rhi::IShaderProgram& program)
{
    const ShaderLayout layout(program);
    CHECK(layout.typeStride("Photon") == kPhotonStride);
    CHECK(layout.storageImageFormat("outputImage") == kOutputFormat);
}
}  // namespace

PhotonMappingPass::PhotonMappingPass(rhi::ComPtr<rhi::IDevice> device) :
    RenderPass(
        std::move(device),
        {
            .type     = kType,
            .settings = pass_settings::bind<
                &PhotonMappingPass::settings,
                &RenderPassOptions::photonMapping,
                &PhotonMappingPass::drawSettings,
                &PhotonMappingPass::onSettingsChanged>(),
        }
    )
{
}

bool PhotonMappingPass::drawSettings(
    Gui::Widgets& widgets, PhotonMappingSettings& editedSettings, const PhotonMappingPass&, const PassEditorContext&
)
{
    bool changed =
        widgets.slider("Max path length", editedSettings.maxPathLength, 2u, PhotonMappingSettings::kMaxPathLength);
    widgets.tooltip(
        "Maximum edges from light to camera, including both sides of a photon merge. 2 gives direct lighting."
    );
    changed |= widgets.slider(
        "Photons per frame",
        editedSettings.photonsPerFrame,
        1u,
        PhotonMappingSettings::kMaxPhotonsPerFrame
    );
    widgets.tooltip("Number of emitted light paths. More photons reduce noise and use more GPU memory.");
    changed |= widgets.slider(
        "Gather radius",
        editedSettings.gatherRadius,
        PhotonMappingSettings::kMinGatherRadius,
        PhotonMappingSettings::kMaxGatherRadius,
        "%.4f",
        true
    );
    widgets.tooltip(
        "Fraction of the scene bounding sphere radius. Smaller values preserve detail and need more photons."
    );

    return changed;
}

void PhotonMappingPass::onSettingsChanged(const PhotonMappingSettings& previous)
{
    optionsChanged = true;
    if (settings.photonsPerFrame != previous.photonsPerFrame || settings.maxPathLength != previous.maxPathLength)
        requestRecompile();
}

RenderPassReflection PhotonMappingPass::reflect(const ResourceCache::DefaultProperties&)
{
    const auto capacity = photonCapacity(settings);

    RenderPassReflection reflection;
    reflection.addColorOutput(kColor, kOutputFormat);
    reflection.addBuffer(kPhotons, capacity, kPhotonStride);
    reflection.addBuffer(
        kHashHeads,
        std::bit_ceil(capacity),
        sizeof(uint32_t),
        rhi::BufferUsage::UnorderedAccess | rhi::BufferUsage::ShaderResource | rhi::BufferUsage::CopyDestination
    );

    return reflection;
}

void PhotonMappingPass::compile(RenderContext*, const CompileData&)
{
    requireStorageFormat(*mpDevice, kOutputFormat);
    sampleIndex = 0;
}

void PhotonMappingPass::setScene(GpuScene* scene)
{
    emission.reset();
    gather.reset();
    sampleIndex = 0;
    mpScene     = scene;
    
    if (!mpScene)
        return;

    const ShaderDefines defines{{"SAMPLE_GENERATOR_TYPE", std::to_string(kUniformSampleGenerator)}};
    emission.emplace(
        *mpDevice,
        RayTracingProgram::Desc{
            .source                  = kEmitShader,
            .maxRecursion            = 1,
            .maxRayPayloadSize       = kMaxRayPayloadSize,
            .maxAttributeSizeInBytes = SceneAccelerationStructures::kTriangleAttributeSize,
            .validateLayout          = validatePhotonLayout,
            .useVisibilityRays       = false,
        },
        defines
    );
    
    gather.emplace(
        *mpDevice,
        RayTracingProgram::Desc{
            .source                  = kGatherShader,
            .maxRecursion            = 1,
            .maxRayPayloadSize       = kMaxRayPayloadSize,
            .maxAttributeSizeInBytes = SceneAccelerationStructures::kTriangleAttributeSize,
            .validateLayout          = validateGatherLayout,
            .useVisibilityRays       = true,
        },
        defines
    );
}

void PhotonMappingPass::onSceneUpdates(RenderContext*, SceneUpdateFlags) { sampleIndex = 0; }

void PhotonMappingPass::execute(RenderContext* context, const RenderData& renderData)
{
    if (consumeOptionsChanged(renderData, optionsChanged))
        sampleIndex = 0;
    if (!prepareSceneOrClear(*context, renderData, {kColor}))
        return;

    context->commands->clearBuffer(renderData.getBuffer(kHashHeads));

    const auto     sphere          = mpScene->getBoundingSphere();
    const float    gatherRadius    = sphere.radius * settings.gatherRadius;
    const uint32_t hashBucketCount = std::bit_ceil(photonCapacity(settings));
    const auto     dims            = renderData.getDefaultTextureDims();
    const auto     lightingDefines = mpScene->getLightingDefines();

    const auto bindCommon = [&](ShaderBinder& var)
    {
        const auto uniforms        = var["uniforms"];
        uniforms["maxPathLength"]   = settings.maxPathLength;
        uniforms["photonsPerFrame"] = settings.photonsPerFrame;
        uniforms["sampleIndex"]     = sampleIndex;
        uniforms["hashBucketCount"] = hashBucketCount;
        uniforms["sceneCenter"]     = sphere.center;
        uniforms["sceneRadius"]     = sphere.radius;
        uniforms["gatherRadius"]    = gatherRadius;
        var.bindBuffers(renderData, {kPhotons, kHashHeads});
    };

    if (settings.maxPathLength > 2)
    {
        emission->addDefines(lightingDefines);
        emission->dispatch(*context, *mpScene, {settings.photonsPerFrame, 1, 1}, bindCommon);
    }

    gather->addDefines(lightingDefines);
    gather->dispatch(
        *context,
        *mpScene,
        dims,
        [&](ShaderBinder& var)
        {
            bindCommon(var);
            var["outputImage"] = renderData.getTexture(kColor);
        }
    );

    ++sampleIndex;
}
