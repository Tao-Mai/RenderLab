#pragma once

#include "algorithms/minimal/MinimalPathTracerSettings.h"
#include "render/graph/RenderPass.h"
#include "render/resources/RayTracingProgram.h"

#include <optional>

class MinimalPathTracerPass final : public RenderPass
{
public:
    static constexpr std::string_view kType = "MinimalPathTracer";

    explicit MinimalPathTracerPass(rhi::ComPtr<rhi::IDevice> device);
    RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults) override;
    void                 compile(RenderContext* context, const CompileData& compileData) override;
    void                 setScene(GpuScene* scene) override;
    void                 execute(RenderContext* context, const RenderData& renderData) override;

private:
    static bool drawSettings(
        Gui::Widgets&                widgets,
        MinimalPathTracerSettings&   editedSettings,
        const MinimalPathTracerPass& pass,
        const PassEditorContext&     context
    );

    MinimalPathTracerSettings        settings;
    std::optional<RayTracingProgram> tracer;
    uint32_t                         sampleIndex    = 0;
    bool                             optionsChanged = false;
};
