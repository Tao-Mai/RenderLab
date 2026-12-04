#include "render/Renderer.h"

#include "algorithms/AlgorithmRegistry.h"
#include "asset/BuiltinAssets.h"
#include "core/Config.h"
#include "core/Logger.h"
#include "core/Window.h"
#include "render/RenderContext.h"
#include "render/RhiUtils.h"
#include "render/resources/ShaderBinder.h"
#include "scene/SceneManager.h"

#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <slang-rhi.h>

#include <array>
#include <glm/vec2.hpp>
#include <utility>

namespace
{
constexpr std::array kRequiredDeviceFeatures{
    rhi::Feature::Surface, rhi::Feature::Rasterization, rhi::Feature::ParameterBlock, rhi::Feature::RayTracing
};
}  // namespace

void Renderer::init()
{
    rhi::DeviceDesc desc;
    desc.deviceType                    = rhi::DeviceType::Vulkan;
    desc.requiredFeatures              = kRequiredDeviceFeatures.data();
    desc.requiredFeatureCount          = static_cast<uint32_t>(kRequiredDeviceFeatures.size());
    desc.slang.defaultMatrixLayoutMode = SLANG_MATRIX_LAYOUT_COLUMN_MAJOR;
    desc.persistentShaderCache         = ShaderManager::persistentCache();
    desc.enableValidation              = true;

    rhiCheck(rhi::getRHI()->createDevice(desc, device.writeRef()));
    rhiCheck(device->getQueue(rhi::QueueType::Graphics, queue.writeRef()));
    rhiCheck(device->createFence({}, frameFence.writeRef()));

    shaders.init(*device);
    initSurface();

    resources.init(*device);
    gpuScene.init(*device, resources, shaders);
    sceneGeneration = SceneManager::get().sceneGeneration();
    waitIdle();
    applyConfiguration();
}

void Renderer::waitIdle() { rhiCheck(queue->waitOnHost()); }

void Renderer::waitForFrame(uint64_t value)
{
    auto* fence = frameFence.get();
    rhiCheck(device->waitForFences(1, &fence, &value, true, rhi::kTimeoutInfinite));
}

void Renderer::shutdown() noexcept
{
    waitIdle();

    renderGraph.reset();
    gpuScene.shutdown();
    resources.shutdown();
    blitPipeline.setNull();
    surface.setNull();
    shaders.shutdown();
    frameFence.setNull();
    queue.setNull();
    device.setNull();

    lastSubmittedFrame = 0;
    surfaceDirty       = false;
    appliedGraphId.clear();
    appliedGraphSettings = {};
    appliedPasses        = {};
}

SceneUpdateFlags Renderer::updateScene(glm::uvec2 extent, rhi::ICommandEncoder& commands)
{
    auto&      sceneManager = SceneManager::get();
    const auto generation   = sceneManager.sceneGeneration();
    if (sceneGeneration != generation)
    {
        waitIdle();
        renderGraph.reset();
        gpuScene.shutdown();
        resources.clear();

        // Drain deferred RHI deletions before allocating the new scene.
        waitIdle();
        gpuScene.init(*device, resources, shaders);
        sceneGeneration = generation;
    }

    return gpuScene.update(sceneManager.scene(), extent, commands);
}

void Renderer::applyConfiguration()
{
    const auto& settings      = ConfigManager::get().settings.renderer;
    const auto& configuration = settings.current();
    const bool  graphChanged  = settings.graph != appliedGraphId;
    bool        graphRebuilt  = false;

    if (!renderGraph || graphChanged || configuration.parameters != appliedGraphSettings)
    {
        auto candidate = findAlgorithmGraph(settings.graph)->build(device, configuration.parameters);
        if (!renderGraph || graphChanged || !renderGraph->hasSameTopology(*candidate))
        {
            candidate->setScene(&gpuScene);
            if (renderGraph)
                waitIdle();

            renderGraph  = std::move(candidate);
            graphRebuilt = true;
        }
        appliedGraphId       = settings.graph;
        appliedGraphSettings = configuration.parameters;
    }

    if (graphRebuilt || configuration.passes != appliedPasses)
    {
        renderGraph->applyPassSettings(configuration.passes);
        appliedPasses = configuration.passes;
    }
}


void Renderer::compileGraph()
{
    if (renderGraph->hasExecutable())
        waitIdle();

    RenderContext compileContext{.shaderManager = &shaders, .resources = &resources};
    renderGraph->compile(&compileContext);

    const auto color = renderGraph->getOutputTexture(0);
    CHECK(
        color && color->getDesc().type == rhi::TextureType::Texture2D &&
            rhi::is_set(color->getDesc().usage, rhi::TextureUsage::ShaderResource),
        "first output '{}' of graph '{}' must be a shader-readable color texture",
        renderGraph->getOutputName(0),
        renderGraph->getName()
    );
}

void Renderer::initSurface()
{
    rhiCheck(device->createSurface(
        rhi::WindowHandle::fromHwnd(glfwGetWin32Window(Window::get().nativeHandle())),
        surface.writeRef()
    ));

    const auto [width, height] = Window::get().framebufferSize();
    rhi::SurfaceConfig config;
    config.width             = uint32_t(width);
    config.height            = uint32_t(height);
    config.desiredImageCount = kMaxFramesInFlight + 1;
    config.format            = surface->getInfo().preferredFormat;
    config.usage             = rhi::TextureUsage::RenderTarget;
    rhiCheck(surface->configure(config));

    if (!blitPipeline || blitPipeline->getDesc().targets[0].format != surfaceFormat())
    {
        rhi::ColorTargetDesc color;
        color.format = surfaceFormat();

        rhi::RenderPipelineDesc desc;
        desc.program                       = shaders.getProgram("postprocess/blit.slang", {"vertMain", "fragMain"});
        desc.targets                       = &color;
        desc.targetCount                   = 1;
        desc.depthStencil.depthTestEnable  = false;
        desc.depthStencil.depthWriteEnable = false;
        rhiCheck(device->createRenderPipeline(desc, blitPipeline.writeRef()));
    }
}

void Renderer::syncSurface(uint32_t width, uint32_t height)
{
    const auto& surfaceConfig = *surface->getConfig();
    if (!surfaceDirty && surfaceConfig.width == width && surfaceConfig.height == height)
        return;

    waitIdle();
    surface.setNull();
    initSurface();
    surfaceDirty = false;
}

std::optional<SurfaceFrame> Renderer::beginFrame()
{
    SurfaceFrame frame;
    const auto result = surface->acquireNextImage(frame.colorTarget.writeRef());
    if (SLANG_FAILED(result))
    {
        const auto [width, height] = Window::get().framebufferSize();
        const auto& config = *surface->getConfig();
        if (uint32_t(width) == config.width && uint32_t(height) == config.height)
            rhiCheck(result);

        surfaceDirty = true;

        return std::nullopt;
    }

    const uint64_t submission = lastSubmittedFrame + 1;
    if (submission > kMaxFramesInFlight)
        waitForFrame(submission - kMaxFramesInFlight);

    frame.index = static_cast<uint32_t>(lastSubmittedFrame % kMaxFramesInFlight);
    rhiCheck(queue->createCommandEncoder(frame.commands.writeRef()));

    return frame;
}

void Renderer::renderScene(const SurfaceFrame& frame, float deltaSeconds)
{
    const auto size = frame.colorTarget->getDesc().size;
    const glm::uvec2 extent{size.width, size.height};

    const auto updates = updateScene(extent, *frame.commands);

    applyConfiguration();
    renderGraph->onResize(extent, surfaceFormat());
    if (renderGraph->needsCompilation())
        compileGraph();

    RenderContext context{
        .commands      = frame.commands.get(),
        .shaderManager = &shaders,
        .resources     = &resources,
        .deltaSeconds  = deltaSeconds,
    };

    renderGraph->onSceneUpdates(&context, updates);

    if (renderGraph->needsCompilation())
        compileGraph();

    renderGraph->execute(&context);

    blitSceneOutput(frame);
}

void Renderer::blitSceneOutput(const SurfaceFrame& frame)
{
    auto target = frame.colorTarget->getDefaultView();
    CHECK(target);
    rhi::RenderPassColorAttachment color;
    color.view   = target;
    color.loadOp = rhi::LoadOp::DontCare;

    auto* pass = frame.commands->beginRenderPass({&color, 1});
    CHECK(pass);
    auto* object = pass->bindPipeline(blitPipeline);
    CHECK(object);
    const ShaderBinder root(object);
    root["sourceImage"]  = renderGraph->getOutputTexture(0).get();
    root["pointSampler"] = resources.sampler(BuiltinAssets::Sampler::nearestClamp);
    pass->setRenderState(fullscreenState(frame.colorTarget->getDesc().size));
    pass->draw({3});
    pass->end();
}

void Renderer::present(const SurfaceFrame& frame)
{
    const uint64_t submissionValue = lastSubmittedFrame + 1;
    rhi::ComPtr<rhi::ICommandBuffer> commandBuffer;
    rhiCheck(frame.commands->finish(commandBuffer.writeRef()));
    auto* buffer = commandBuffer.get();
    auto* fence  = frameFence.get();

    rhiCheck(queue->submit({
        .commandBuffers     = &buffer,
        .commandBufferCount = 1,
        .signalFences       = &fence,
        .signalFenceValues  = &submissionValue,
        .signalFenceCount   = 1,
    }));
    lastSubmittedFrame = submissionValue;

    rhiCheck(surface->present());
}
