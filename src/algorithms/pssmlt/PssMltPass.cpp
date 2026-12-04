#include "algorithms/pssmlt/PssMltPass.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/graph/RenderPassSettings.h"
#include "render/resources/ShaderLayout.h"

#include <array>
#include <format>
#include <utility>

namespace
{
constexpr auto       kFormat              = rhi::Format::RGBA32Float;
constexpr uint32_t   kCameraDimensions    = 2;
constexpr uint32_t   kDimensionsPerBounce = 9;
constexpr uint32_t   kSampleStride        = 20;
constexpr uint32_t   kSplatChannels       = 4;
constexpr std::array kCdfBuffers{"bootstrapCdf0", "bootstrapCdf1"};

void validateMutateLayout(rhi::IShaderProgram& program)
{
    CHECK(ShaderLayout(program).typeStride("PssMltSample") == kSampleStride);
}
}  // namespace

PssMltPass::PssMltPass(rhi::ComPtr<rhi::IDevice> device) :
    RenderPass(
        std::move(device),
        {
            .type = kType,
            .settings =
                pass_settings::bind<&PssMltPass::settings, &PssMltPass::drawSettings, &PssMltPass::onSettingsChanged>(
                    "pssMlt"
                ),
        }
    ),
    bootstrapProgram(
        *this->device, {.source = "algorithms/pssmlt/shaders/bootstrap.slang"}, {{"SAMPLE_GENERATOR_TYPE", "1"}}
    ),
    scanProgram(*this->device, {.source = "algorithms/pssmlt/shaders/scan.slang"}),
    initializeProgram(
        *this->device, {.source = "algorithms/pssmlt/shaders/initialize.slang"}, {{"SAMPLE_GENERATOR_TYPE", "1"}}
    ),
    mutateProgram(
        *this->device,
        {.source = "algorithms/pssmlt/shaders/mutate.slang", .validateLayout = validateMutateLayout},
        {{"SAMPLE_GENERATOR_TYPE", "1"}}
    ),
    normalizeProgram(*this->device, {.source = "algorithms/pssmlt/shaders/normalize.slang"}),
    resolveProgram(*this->device, {.source = "algorithms/pssmlt/shaders/resolve.slang"})
{
}

bool PssMltPass::drawSettings(
    Gui::Widgets& widgets, PssMltSettings& edited, const PssMltPass& pass
)
{
    widgets.text(std::format("Accumulated mutation frames: {}", pass.settings.accumulate ? pass.frameIndex : 1));
    bool changed = widgets.checkbox("Accumulate samples", edited.accumulate);
    changed |= widgets.slider("Max indirect bounces", edited.maxBounces, 0u, PssMltSettings::kMaxBounces);
    changed |= widgets.checkbox("Russian roulette", edited.useRussianRoulette);
    changed |= widgets.slider("Chains", edited.chainCount, 1u, PssMltSettings::kMaxChains);
    changed |= widgets.slider("Bootstrap samples", edited.bootstrapSamples, 1u, PssMltSettings::kMaxBootstrapSamples);
    changed |= widgets.slider("Mutations per frame", edited.mutationsPerFrame, 1u, PssMltSettings::kMaxMutationsPerFrame);
    changed |= widgets.slider("Large step probability", edited.largeStepProbability, 0.01f, 1.0f);
    changed |= widgets.slider("Minimum mutation step", edited.minStep, 0.00001f, edited.maxStep);
    changed |= widgets.slider("Maximum mutation step", edited.maxStep, edited.minStep, 0.5f);
    changed |= widgets.checkbox("Combine independent large steps", edited.combineLargeSteps);
    widgets.tooltip(
        "Balance MIS combines all large-step proposals with the Metropolis estimator, including rejected proposals."
    );

    return changed;
}

void PssMltPass::onSettingsChanged(const PssMltSettings& previous)
{
    optionsChanged = true;
    if (settings.chainCount != previous.chainCount || settings.bootstrapSamples != previous.bootstrapSamples ||
        settings.maxBounces != previous.maxBounces)
        requestRecompile();
}

RenderPassReflection PssMltPass::reflect(const ResourceCache::DefaultProperties& defaults)
{
    const auto bufferUsage =
        rhi::BufferUsage::UnorderedAccess | rhi::BufferUsage::ShaderResource | rhi::BufferUsage::CopyDestination;
    const uint32_t dimensionCount = kCameraDimensions + kDimensionsPerBounce * (settings.maxBounces + 1u);

    RenderPassReflection reflection;
    reflection.addColorOutput("color", kFormat, rhi::TextureUsage::ShaderResource);
    reflection.addColorOutput("sampleDensity", kFormat, rhi::TextureUsage::ShaderResource);
    reflection.addBuffer("primarySamples", size_t(settings.chainCount) * dimensionCount, sizeof(float), bufferUsage);
    reflection.addBuffer("chains", settings.chainCount, kSampleStride, bufferUsage);
    reflection.addBuffer("splats", size_t(defaults.dims.x) * defaults.dims.y * kSplatChannels, sizeof(uint32_t), bufferUsage);
    reflection.addBuffer("normalization", 2, sizeof(uint32_t), bufferUsage);
    reflection.addBuffer("normalizationBatch", 2, sizeof(uint32_t), bufferUsage);
    for (const auto* name : kCdfBuffers)
        reflection.addBuffer(name, settings.bootstrapSamples, sizeof(float), bufferUsage);

    return reflection;
}

void PssMltPass::compile(RenderContext*, const CompileData&)
{
    settings.validate();
    requireRayQuery(*device);
    requireStorageFormat(*device, kFormat, true);
    frameIndex = 0;
}

void PssMltPass::setScene(GpuScene* nextScene)
{
    scene      = nextScene;
    frameIndex = 0;
}

void PssMltPass::onSceneUpdates(RenderContext*, SceneUpdateFlags) { frameIndex = 0; }

void PssMltPass::bindSampling(ShaderBinder& var, const RenderData& data) const
{
    const auto uniforms              = var["uniforms"];
    uniforms["frameDim"]             = data.getDefaultTextureDims();
    uniforms["maxBounces"]           = settings.maxBounces;
    uniforms["chainCount"]           = settings.chainCount;
    uniforms["bootstrapSamples"]     = settings.bootstrapSamples;
    uniforms["mutationsPerFrame"]    = settings.mutationsPerFrame;
    uniforms["frameIndex"]           = frameIndex;
    uniforms["seed"]                 = settings.seed;
    uniforms["useRussianRoulette"]   = uint32_t(settings.useRussianRoulette);
    uniforms["combineLargeSteps"]    = uint32_t(settings.combineLargeSteps);
    uniforms["largeStepProbability"] = settings.largeStepProbability;
    uniforms["minStep"]              = settings.minStep;
    uniforms["maxStep"]              = settings.maxStep;
}

void PssMltPass::bootstrap(RenderContext* context, const RenderData& data, rhi::IAccelerationStructure* tlas)
{
    bootstrapProgram.dispatch(
        *context,
        *scene,
        tlas,
        {settings.bootstrapSamples, 1, 1},
        [&](ShaderBinder& var)
        {
            bindSampling(var, data);
            var["bootstrapCdf"] = data.getBuffer(kCdfBuffers[0]);
        }
    );

    uint32_t sourceIndex = 0;
    for (uint32_t stride = 1; stride < settings.bootstrapSamples; stride *= 2)
    {
        scanProgram.dispatch(
            *context,
            {settings.bootstrapSamples, 1, 1},
            [&](ShaderBinder& var)
            {
                var["source"]           = data.getBuffer(kCdfBuffers[sourceIndex]);
                var["destination"]      = data.getBuffer(kCdfBuffers[1 - sourceIndex]);
                var["params"]["count"]  = settings.bootstrapSamples;
                var["params"]["stride"] = stride;
            }
        );
        sourceIndex = 1 - sourceIndex;
    }

    initializeProgram.dispatch(
        *context,
        *scene,
        tlas,
        {settings.chainCount, 1, 1},
        [&](ShaderBinder& var)
        {
            bindSampling(var, data);
            var["bootstrapCdf"] = data.getBuffer(kCdfBuffers[sourceIndex]);
            var.bindBuffers(data, {"chains", "primarySamples", "normalization"});
        }
    );
}

void PssMltPass::execute(RenderContext* context, const RenderData& data)
{
    if (consumeOptionsChanged(data, optionsChanged))
        frameIndex = 0;
    if (!prepareSceneOrClear(*context, data, {"color", "sampleDensity"}))
        return;

    const auto lightingDefines = scene->getLightingDefines();
    for (auto* program : {&bootstrapProgram, &initializeProgram, &mutateProgram})
        program->addDefines(lightingDefines);

    auto& commands = *context->commands;
    auto* tlas     = scene->prepareRayTracing(commands);
    if (frameIndex == 0)
        bootstrap(context, data, tlas);

    commands.clearBuffer(data.getBuffer("splats"));
    commands.clearBuffer(data.getBuffer("normalizationBatch"));
    mutateProgram.dispatch(
        *context,
        *scene,
        tlas,
        {settings.chainCount, 1, 1},
        [&](ShaderBinder& var)
        {
            bindSampling(var, data);
            var.bindBuffers(data, {"chains", "primarySamples", "splats", "normalization", "normalizationBatch"});
        }
    );

    // This frame used one fixed normalization estimate. Updating b only affects
    // subsequent frames; resolved history already includes its own MIS weights.
    normalizeProgram.dispatchGroups(
        *context,
        {1, 1, 1},
        [&](ShaderBinder& var) { var.bindBuffers(data, {"normalization", "normalizationBatch"}); }
    );

    resolveProgram.dispatch(
        *context,
        data.getDefaultTextureDims(),
        [&](ShaderBinder& var)
        {
            var.bindBuffers(data, {"splats"});
            var.bindTextures(data, {"color", "sampleDensity"});
            var["params"]["frameDim"]      = data.getDefaultTextureDims();
            var["params"]["mutationCount"] = float(settings.chainCount) * settings.mutationsPerFrame;
            var["params"]["sampleWeight"]  = settings.accumulate ? 1.0f / float(frameIndex + 1u) : 1.0f;
        }
    );
    ++frameIndex;
}
