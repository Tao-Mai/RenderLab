#pragma once

#include "algorithms/path_reuse/PathReuseSettings.h"
#include "render/graph/RenderPass.h"
#include "render/resources/ComputeProgram.h"

class PathReusePass final : public RenderPass
{
public:
    static constexpr std::string_view kType = "PathReuse";

    explicit PathReusePass(rhi::ComPtr<rhi::IDevice> device);
    RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults) override;
    void                 compile(RenderContext* context, const CompileData& compileData) override;
    void                 setScene(GpuScene* scene) override;
    void                 onSceneUpdates(RenderContext* context, SceneUpdateFlags updates) override;
    void                 execute(RenderContext* context, const RenderData& renderData) override;

private:
    static bool drawSettings(
        Gui::Widgets&            widgets,
        PathReuseSettings&       editedSettings,
        const PathReusePass&     pass,
        const PassEditorContext& context
    );
    void onSettingsChanged(const PathReuseSettings& previous);

    PathReuseSettings settings;
    ComputeProgram    traceProgram;
    ComputeProgram    reuseProgram;
    uint32_t          sampleIndex    = 0;
    bool              optionsChanged = false;
};
