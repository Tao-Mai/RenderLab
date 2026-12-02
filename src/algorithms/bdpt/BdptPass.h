#pragma once

#include "algorithms/bdpt/BdptSettings.h"
#include "render/graph/RenderPass.h"
#include "render/resources/ComputeProgram.h"

class BdptPass final : public RenderPass
{
public:
    static constexpr std::string_view kType = "BDPT";

    explicit BdptPass(rhi::ComPtr<rhi::IDevice> device);
    RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults) override;
    void                 compile(RenderContext* context, const CompileData& compileData) override;
    void                 setScene(GpuScene* scene) override;
    void                 onSceneUpdates(RenderContext* context, SceneUpdateFlags updates) override;
    void                 execute(RenderContext* context, const RenderData& renderData) override;

private:
    static bool drawSettings(
        Gui::Widgets& widgets, BdptSettings& editedSettings, const BdptPass& pass, const PassEditorContext& context
    );

    BdptSettings   settings;
    ComputeProgram tracer;
    ComputeProgram resolve;
    uint32_t       sampleIndex    = 0;
    bool           optionsChanged = false;
};
