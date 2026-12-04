#pragma once

#include "render/graph/RenderPass.h"
#include "render/resources/RayTracingProgram.h"

#include <optional>

class RestirPathTracerPass final : public RenderPass
{
public:
    static constexpr std::string_view kType = "RestirPathTracer";

    explicit RestirPathTracerPass(rhi::ComPtr<rhi::IDevice> device);
    RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults) override;
    void                 compile(RenderContext* context, const CompileData& compileData) override;
    void                 setScene(GpuScene* scene) override;
    void                 onSceneUpdates(RenderContext* context, SceneUpdateFlags updates) override;
    void                 execute(RenderContext* context, const RenderData& renderData) override;

private:
    std::optional<RayTracingProgram> temporalProgram;
    std::optional<RayTracingProgram> spatialProgram;
    uint32_t                         sampleSeed = 0;
};
