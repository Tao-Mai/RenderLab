#include "algorithms/control_variates/ImageSpaceControlVariatesPass.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/graph/RenderPassSettings.h"
#include "render/resources/ShaderLayout.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace
{
constexpr auto     kFormat            = rhi::Format::RGBA32Float;
constexpr uint32_t kMomentsStride     = 72;
constexpr uint32_t kHalfCount         = 2;
constexpr uint32_t kControlSeedOffset = 0x80000000u;
constexpr uint32_t kGradientMode      = 0;
constexpr uint32_t kCaptureMode       = 1;
constexpr uint32_t kReRenderingMode   = 2;

void validateSampleLayout(rhi::IShaderProgram& program)
{
    CHECK(ShaderLayout(program).typeStride("SampleMoments") == kMomentsStride);
}

// These edits change shared visibility or emitter sampling, so the old control
// image no longer describes the transport used by the paired path tracer.
bool changesVisibilityOrEmission(const MaterialTable& previous, const MaterialTable& current)
{
    const auto before = previous.data();
    const auto after  = current.data();
    if (before.size() != after.size())
        return true;

    for (size_t index = 0; index < before.size(); ++index)
    {
        const auto& a = before[index];
        const auto& b = after[index];
        if (a.emissiveColor != b.emissiveColor || a.emissiveFactor != b.emissiveFactor ||
            a.emissiveTexture != b.emissiveTexture || a.alphaMode != b.alphaMode)
            return true;
        if (a.alphaMode == kAlphaModeMask &&
            (a.alphaCutoff != b.alphaCutoff || a.baseColor.a != b.baseColor.a ||
             a.baseColorTexture != b.baseColorTexture))
            return true;
    }

    return false;
}
}  // namespace

ImageSpaceControlVariatesPass::ImageSpaceControlVariatesPass(rhi::ComPtr<rhi::IDevice> device, bool accumulate) :
    RenderPass(
        std::move(device),
        {
            .type     = kType,
            .settings = pass_settings::bind<
                &ImageSpaceControlVariatesPass::settings,
                &RenderPassOptions::controlVariates,
                &ImageSpaceControlVariatesPass::drawSettings,
                &ImageSpaceControlVariatesPass::onSettingsChanged>(),
        }
    ),
    sampleProgram(
        *mpDevice,
        {.source = "algorithms/control_variates/shaders/sample.slang", .validateLayout = validateSampleLayout},
        {{"SAMPLE_GENERATOR_TYPE", "1"}}
    ),
    initializeProgram(*mpDevice, {.source = "algorithms/control_variates/shaders/initialize.slang"}),
    iterateProgram(*mpDevice, {.source = "algorithms/control_variates/shaders/iterate.slang"}),
    poissonProgram(*mpDevice, {.source = "algorithms/control_variates/shaders/poisson.slang"}),
    resolveProgram(*mpDevice, {.source = "algorithms/control_variates/shaders/resolve.slang"}),
    rerenderProgram(*mpDevice, {.source = "algorithms/control_variates/shaders/rerender.slang"}),
    accumulate(accumulate)
{
}

void ImageSpaceControlVariatesPass::resetHistory()
{
    sampleCount        = 0;
    controlSampleCount = 0;
    frameIndex         = 0;
    editedMaterials    = false;
    controlMaterials.reset();
}

void ImageSpaceControlVariatesPass::onSettingsChanged(const ImageSpaceControlVariatesSettings& previous)
{
    optionsChanged = true;
    if (settings.mode != previous.mode || settings.maxBounces != previous.maxBounces ||
        settings.seed != previous.seed || settings.controlSamples != previous.controlSamples)
        resetHistory();
    if (settings.mode != previous.mode)
        requestRecompile();
}

RenderPassReflection ImageSpaceControlVariatesPass::reflect(const ResourceCache::DefaultProperties& defaults)
{
    const size_t momentCount = size_t(defaults.dims.x) * defaults.dims.y * kHalfCount;

    RenderPassReflection reflection;
    reflection.addColorOutput("color", kFormat);
    for (const auto* name : {"solutionA", "solutionB", "variance"})
        reflection.addStorageTexture(name, kFormat);
    reflection.addBuffer("moments", momentCount, kMomentsStride);
    if (settings.mode == ControlVariatesMode::ReRendering)
        reflection.addBuffer("controlMoments", momentCount, kMomentsStride);

    return reflection;
}

void ImageSpaceControlVariatesPass::compile(RenderContext*, const CompileData&)
{
    requireRayQuery(*mpDevice);
    requireStorageFormat(*mpDevice, kFormat, true);
    resetHistory();
}

void ImageSpaceControlVariatesPass::setScene(GpuScene* scene)
{
    mpScene = scene;
    resetHistory();
}

void ImageSpaceControlVariatesPass::onSceneUpdates(RenderContext*, SceneUpdateFlags updates)
{
    if (settings.mode == ControlVariatesMode::ReRendering && updates == SceneUpdateFlags::Materials &&
        controlMaterials && controlSampleCount >= settings.controlSamples &&
        !changesVisibilityOrEmission(*controlMaterials, mpScene->getMaterialTable()))
    {
        sampleCount     = 0;
        frameIndex      = 0;
        editedMaterials = true;

        return;
    }
    resetHistory();
}

void ImageSpaceControlVariatesPass::sample(
    RenderContext* context, const RenderData& data, uint32_t mode, uint32_t count
)
{
    auto*          tlas    = mpScene->prepareRayTracing(*context->commands);
    const auto     dims    = data.getDefaultTextureDims();
    const bool     capture = mode == kCaptureMode;
    const uint32_t index   = capture ? controlSampleCount : sampleCount;
    const uint32_t seed    = settings.seed + (capture ? kControlSeedOffset : 0u) +
        (!accumulate && !capture ? frameIndex * settings.samplesPerFrame : 0u);

    sampleProgram.addDefines(mpScene->getLightingDefines());
    sampleProgram.dispatch(
        *context,
        *mpScene,
        tlas,
        dims,
        [&](ShaderBinder& var)
        {
            const auto& reference = controlMaterials ? *controlMaterials : mpScene->getMaterialTable();
            reference.bind(var.object(), var["controlMaterials"].cursor());

            const auto params     = var["params"];
            params["frameDim"]    = dims;
            params["maxBounces"]  = settings.maxBounces;
            params["sampleIndex"] = index;
            params["sampleCount"] = count;
            params["seed"]        = seed;
            params["mode"]        = mode;
            var["moments"]        = data.getBuffer(capture ? "controlMoments" : "moments");
        }
    );

    if (capture)
        controlSampleCount += count;
    else
        sampleCount += count;
}

void ImageSpaceControlVariatesPass::reconstruct(RenderContext* context, const RenderData& data, bool controlOnly)
{
    const auto     dims           = data.getDefaultTextureDims();
    const bool     cross          = !controlOnly && settings.reconstruction == ControlVariatesReconstruction::CrossWeighted;
    const bool     rerender       = !controlOnly && settings.mode == ControlVariatesMode::ReRendering;
    auto*          moments        = data.getBuffer(controlOnly ? "controlMoments" : "moments");
    const uint32_t count          = controlOnly ? controlSampleCount : sampleCount;
    const uint32_t reconstruction = std::to_underlying(settings.reconstruction);

    const auto bindStatistics = [&](const ShaderBinder::Field& stats, uint32_t half)
    {
        stats["frameDim"]    = dims;
        stats["sampleCount"] = count;
        stats["halfIndex"]   = half;
        stats["crossWeight"] = uint32_t(cross);
    };

    for (uint32_t half = 0; half < (cross ? kHalfCount : 1u); ++half)
    {
        auto* source = data.getTexture("solutionA");
        auto* target = data.getTexture("solutionB");

        if (rerender)
        {
            rerenderProgram.dispatch(
                *context,
                dims,
                [&](ShaderBinder& var)
                {
                    const auto params            = var["params"];
                    bindStatistics(params["stats"], half);
                    params["controlSampleCount"] = controlSampleCount;
                    params["reconstruction"]     = reconstruction;
                    params["prefilter"]          = uint32_t(settings.prefilter);
                    var["moments"]               = moments;
                    var["controlMoments"]        = data.getBuffer("controlMoments");
                    var["outputImage"]           = source;
                }
            );
        }
        else
        {
            initializeProgram.dispatch(
                *context,
                dims,
                [&](ShaderBinder& var)
                {
                    bindStatistics(var["params"], half);
                    var["moments"]       = moments;
                    var["outputImage"]   = source;
                    var["varianceImage"] = data.getTexture("variance");
                }
            );

            const uint32_t iterations = controlOnly || settings.reconstruction == ControlVariatesReconstruction::Primal
                ? 0u
                : settings.iterations;
            const bool     poisson       = settings.reconstruction == ControlVariatesReconstruction::WeightedPoisson;
            float          varianceScale = 1.0f;

            for (uint32_t iteration = 0; iteration < iterations; ++iteration)
            {
                auto& step = poisson ? poissonProgram : iterateProgram;
                step.dispatch(
                    *context,
                    dims,
                    [&](ShaderBinder& var)
                    {
                        const auto params = var["params"];
                        bindStatistics(params["stats"], half);
                        if (poisson)
                            params["poissonAlpha"] = settings.poissonAlpha;
                        else
                        {
                            params["reconstruction"] = reconstruction;
                            params["varianceScale"]  = varianceScale;
                        }
                        var["moments"]       = moments;
                        var["inputImage"]    = source;
                        var["outputImage"]   = target;
                        var["varianceImage"] = data.getTexture("variance");
                    }
                );
                std::swap(source, target);
                varianceScale /= 1.0f + settings.varianceEpsilon + 4.0f * std::exp2(-float(iteration));
            }
        }

        resolveProgram.dispatch(
            *context,
            dims,
            [&](ShaderBinder& var)
            {
                const auto params     = var["params"];
                params["frameDim"]    = dims;
                params["halfIndex"]   = half;
                params["crossWeight"] = uint32_t(cross);
                var["inputImage"]     = source;
                var["resultImage"]    = data.getTexture("color");
            }
        );
    }
}

void ImageSpaceControlVariatesPass::execute(RenderContext* context, const RenderData& data)
{
    consumeOptionsChanged(data, optionsChanged);
    if (!prepareSceneOrClear(*context, data, {"color"}))
        return;

    if (settings.mode == ControlVariatesMode::ReRendering && !editedMaterials)
    {
        if (!controlMaterials)
            controlMaterials = mpScene->getMaterialTable().snapshot();
        if (controlSampleCount < settings.controlSamples)
            sample(
                context,
                data,
                kCaptureMode,
                std::min(settings.samplesPerFrame, settings.controlSamples - controlSampleCount)
            );
        reconstruct(context, data, true);

        return;
    }

    if (!accumulate)
        sampleCount = 0;
    sample(
        context,
        data,
        settings.mode == ControlVariatesMode::GradientDomain ? kGradientMode : kReRenderingMode,
        settings.samplesPerFrame
    );
    reconstruct(context, data, false);
    ++frameIndex;
}
