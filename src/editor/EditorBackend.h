#pragma once
#include <array>
#include <slang-rhi.h>
#include "render/Renderer.h"

class EditorBackend
{
public:
    ~EditorBackend();
    void init();
    void beginFrame();
    void render(const SurfaceFrame& surfaceFrame);
    void shutdown() noexcept;

private:
    void createPipeline(rhi::Format format);

    bool                              contextCreated         = false;
    bool                              glfwBackendInitialized = false;
    rhi::ComPtr<rhi::IRenderPipeline> pipeline;
    rhi::ComPtr<rhi::ITexture>        fontTexture;
    rhi::ComPtr<rhi::ITextureView>    fontView;
    rhi::ComPtr<rhi::ISampler>        linearSampler;
    struct Frame
    {
        rhi::ComPtr<rhi::IBuffer> vertices;
        rhi::ComPtr<rhi::IBuffer> indices;
    };
    std::array<Frame, Renderer::kMaxFramesInFlight> frames;
};
