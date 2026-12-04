#pragma once

#include "algorithms/gdpt/GdptSettings.h"
#include "render/graph/RenderPass.h"
#include "render/resources/ComputeProgram.h"

class GdptPass final : public RenderPass
{
public:
    static constexpr std::string_view kType = "GradientDomainPathTracing";

    explicit GdptPass(rhi::ComPtr<rhi::IDevice> device);
    RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults) override;
    void                 compile(RenderContext* context, const CompileData& compileData) override;
    void                 setScene(GpuScene* scene) override;
    void                 onSceneUpdates(RenderContext* context, SceneUpdateFlags updates) override;
    void                 execute(RenderContext* context, const RenderData& data) override;

private:
    static bool drawSettings(Gui::Widgets&, GdptSettings&, const GdptPass&);
    void        onSettingsChanged(const GdptSettings& previous);

    GdptSettings   settings;
    ComputeProgram sampleProgram;
    ComputeProgram resolveProgram;
    uint64_t       sampleCount = 0;
};
