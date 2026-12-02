#include "algorithms/gdmlt/GdMltPass.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/graph/RenderPassSettings.h"
#include "render/resources/ShaderLayout.h"

#include <array>
#include <utility>

namespace
{
constexpr auto       kFormat              = rhi::Format::RGBA32Float;
constexpr uint32_t   kDimensionsPerVertex = 8;
constexpr uint32_t   kPathDimensions      = 5;
constexpr uint32_t   kSampleStride        = 40;
constexpr uint32_t   kSplatChannels       = 10;
constexpr std::array kOutputs{"primal", "gradientX", "gradientY", "sampleDensity", "direct"};
constexpr std::array kCdfBuffers{"bootstrapCdf0", "bootstrapCdf1"};

void validateMutateLayout(rhi::IShaderProgram& program)
{
    CHECK(ShaderLayout(program).typeStride("ExtendedPathSample") == kSampleStride);
}

ShaderDefines baseDefines() { return {{"SAMPLE_GENERATOR_TYPE", "1"}}; }
}  // namespace

GdMltPass::GdMltPass(rhi::ComPtr<rhi::IDevice> device, bool accumulate) :
    RenderPass(
        std::move(device),
        {
            .type     = kType,
            .settings = pass_settings::bind<
                &GdMltPass::settings,
                &RenderPassOptions::gdMlt,
                &GdMltPass::drawSettings,
                &GdMltPass::onSettingsChanged>(),
        },
        1
    ),
    bootstrapProgram(*mpDevice, {.source = "algorithms/gdmlt/shaders/bootstrap.slang"}, baseDefines()),
    scanProgram(*mpDevice, {.source = "algorithms/gdmlt/shaders/scan.slang"}),
    initializeProgram(*mpDevice, {.source = "algorithms/gdmlt/shaders/initialize.slang"}, baseDefines()),
    mutateProgram(
        *mpDevice,
        {.source = "algorithms/gdmlt/shaders/mutate.slang", .validateLayout = validateMutateLayout},
        baseDefines()
    ),
    directProgram(*mpDevice, {.source = "algorithms/gdmlt/shaders/direct.slang"}, baseDefines()),
    resolveProgram(*mpDevice, {.source = "algorithms/gdmlt/shaders/resolve.slang"}),
    normalizeProgram(*mpDevice, {.source = "algorithms/gdmlt/shaders/normalize.slang"}),
    accumulate(accumulate)
{
}

void GdMltPass::onSettingsChanged(const GdMltSettings& previous)
{
    // Reconstruction can be compared on the same accumulated observations.
    auto samplingPrevious             = previous;
    samplingPrevious.reconstruction   = settings.reconstruction;
    samplingPrevious.solverIterations = settings.solverIterations;
    samplingPrevious.irlsIterations   = settings.irlsIterations;
    samplingPrevious.irlsEpsilon      = settings.irlsEpsilon;
    if (samplingPrevious == settings)
        return;

    optionsChanged = true;
    if (settings.chainCount != previous.chainCount || settings.bootstrapSamples != previous.bootstrapSamples ||
        settings.maxPathLength != previous.maxPathLength)
        requestRecompile();
}

RenderPassReflection GdMltPass::reflect(const ResourceCache::DefaultProperties& defaults)
{
    const auto bufferUsage =
        rhi::BufferUsage::UnorderedAccess | rhi::BufferUsage::ShaderResource | rhi::BufferUsage::CopyDestination;

    RenderPassReflection reflection;
    for (const auto* name : kOutputs)
        reflection.addColorOutput(name, kFormat, rhi::TextureUsage::ShaderResource);

    reflection.addBuffer(
        "primarySamples",
        size_t(settings.chainCount) * (kPathDimensions + kDimensionsPerVertex * settings.maxPathLength),
        sizeof(float),
        bufferUsage
    );
    reflection.addBuffer("chains", settings.chainCount, kSampleStride, bufferUsage);
    reflection.addBuffer("splats", size_t(defaults.dims.x) * defaults.dims.y * kSplatChannels, sizeof(uint32_t), bufferUsage);
    reflection.addBuffer("normalization", 2, sizeof(uint32_t), bufferUsage);
    reflection.addBuffer("normalizationBatch", 2, sizeof(uint32_t), bufferUsage);
    
    for (const auto* name : kCdfBuffers)
        reflection.addBuffer(name, settings.bootstrapSamples, sizeof(float), bufferUsage);

    return reflection;
}

void GdMltPass::compile(RenderContext*, const CompileData&)
{
    settings.validate();
    requireRayQuery(*mpDevice);
    requireStorageFormat(*mpDevice, kFormat);
    frameIndex = 0;
}

void GdMltPass::setScene(GpuScene* scene)
{
    mpScene    = scene;
    frameIndex = 0;
}

void GdMltPass::onSceneUpdates(RenderContext*, SceneUpdateFlags) { frameIndex = 0; }

void GdMltPass::bindSampling(ShaderBinder& var, const RenderData& data) const
{
    const auto uniforms              = var["uniforms"];
    uniforms["frameDim"]             = data.getDefaultTextureDims();
    uniforms["maxPathLength"]        = settings.maxPathLength;
    uniforms["chainCount"]           = settings.chainCount;
    uniforms["bootstrapSamples"]     = settings.bootstrapSamples;
    uniforms["mutationsPerFrame"]    = settings.mutationsPerFrame;
    uniforms["frameIndex"]           = frameIndex;
    uniforms["seed"]                 = settings.seed;
    uniforms["separateDirect"]       = uint32_t(settings.separateDirect);
    uniforms["largeStepProbability"] = settings.largeStepProbability;
    uniforms["minStep"]              = settings.minStep;
    uniforms["maxStep"]              = settings.maxStep;
    uniforms["alpha"]                = settings.alpha;
}

void GdMltPass::bootstrap(RenderContext* context, const RenderData& data, rhi::IAccelerationStructure* tlas)
{
    bootstrapProgram.dispatch(
        *context,
        *mpScene,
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
        *mpScene,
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

void GdMltPass::execute(RenderContext* context, const RenderData& data)
{
    if (consumeOptionsChanged(data, optionsChanged))
        frameIndex = 0;
    if (!prepareSceneOrClear(*context, data, {"primal", "gradientX", "gradientY", "sampleDensity", "direct"}))
        return;

    const auto lightingDefines = mpScene->getLightingDefines();
    for (auto* program : {&bootstrapProgram, &initializeProgram, &mutateProgram, &directProgram})
        program->addDefines(lightingDefines);

    auto& commands = *context->commands;
    auto* tlas     = mpScene->prepareRayTracing(commands);
    if (frameIndex == 0)
        bootstrap(context, data, tlas);
    if (frameIndex == 0 || !accumulate)
        commands.clearBuffer(data.getBuffer("splats"));
    commands.clearBuffer(data.getBuffer("normalizationBatch"));

    const auto dims = data.getDefaultTextureDims();
    directProgram.dispatch(
        *context,
        *mpScene,
        tlas,
        dims,
        [&](ShaderBinder& var)
        {
            bindSampling(var, data);
            var["direct"]                       = data.getTexture("direct");
            var["directParams"]["sampleWeight"] = accumulate ? 1.0f / float(frameIndex + 1) : 1.0f;
        }
    );

    mutateProgram.dispatch(
        *context,
        *mpScene,
        tlas,
        {settings.chainCount, 1, 1},
        [&](ShaderBinder& var)
        {
            bindSampling(var, data);
            var.bindBuffers(data, {"chains", "primarySamples", "splats", "normalizationBatch"});
        }
    );
    ++frameIndex;

    normalizeProgram.dispatchGroups(
        *context,
        {1, 1, 1},
        [&](ShaderBinder& var) { var.bindBuffers(data, {"normalization", "normalizationBatch"}); }
    );

    const float mutationCount = float(settings.chainCount) * settings.mutationsPerFrame * (accumulate ? frameIndex : 1);
    resolveProgram.dispatch(
        *context,
        dims,
        [&](ShaderBinder& var)
        {
            var.bindBuffers(data, {"splats", "normalization"});
            var.bindTextures(data, {"primal", "gradientX", "gradientY", "sampleDensity"});
            var["params"]["frameDim"]      = dims;
            var["params"]["mutationCount"] = mutationCount;
        }
    );
}
