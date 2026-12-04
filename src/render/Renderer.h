#pragma once

#include "core/utils/NonCopyable.h"
#include <slang-rhi.h>
#include "render/RenderConfig.h"
#include "render/GpuScene.h"
#include "render/RenderContext.h"
#include "render/graph/RenderGraph.h"
#include "render/resources/RenderResourceManager.h"
#include "render/resources/ShaderManager.h"

#include <cstdint>
#include <glm/vec2.hpp>
#include <memory>
#include <optional>

struct SurfaceFrame
{
    rhi::ComPtr<rhi::ICommandEncoder> commands;
    rhi::ComPtr<rhi::ITexture>        colorTarget;
    uint32_t                          index;
};

class Renderer final : private NonCopyable
{
public:
    static constexpr uint32_t kMaxFramesInFlight = 2;

    [[nodiscard]] static Renderer& get()
    {
        static Renderer instance;

        return instance;
    }

    void init();
    void syncSurface(uint32_t width, uint32_t height);
    [[nodiscard]] std::optional<SurfaceFrame> beginFrame();
    void renderScene(const SurfaceFrame& frame, float deltaSeconds);
    void present(const SurfaceFrame& frame);
    void waitIdle();
    void shutdown() noexcept;

    [[nodiscard]] rhi::IDevice&  getDevice() { return *device; }
    [[nodiscard]] rhi::Format    surfaceFormat() const { return surface->getConfig()->format; }
    [[nodiscard]] ShaderManager& getShaderManager() { return shaders; }
    void                         renderUI();

private:
    Renderer() = default;
    ~Renderer() = default;

    SceneUpdateFlags updateScene(glm::uvec2 extent, rhi::ICommandEncoder& commands);
    void applyConfiguration();
    void compileGraph();

    void initSurface();
    void blitSceneOutput(const SurfaceFrame& frame);
    void waitForFrame(uint64_t value);

    rhi::ComPtr<rhi::ISurface>        surface;
    rhi::ComPtr<rhi::IRenderPipeline> blitPipeline;
    rhi::ComPtr<rhi::ICommandQueue>   queue;
    rhi::ComPtr<rhi::IFence>          frameFence;
    ShaderManager                     shaders;
    rhi::ComPtr<rhi::IDevice>         device;
    RenderResourceManager             resources;
    GpuScene                          gpuScene;
    uint64_t                          sceneGeneration = 0;
    std::string                       appliedGraphId;
    GraphParameters                   appliedGraphSettings;
    RenderPassOptions                 appliedPasses;
    uint64_t                          lastSubmittedFrame = 0;
    bool                              surfaceDirty       = false;
    std::shared_ptr<RenderGraph>      renderGraph;
};
