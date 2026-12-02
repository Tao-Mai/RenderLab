#pragma once

#include "algorithms/gdmlt/GdMltSettings.h"
#include "render/graph/RenderPass.h"
#include "render/resources/ComputeProgram.h"

class GdMltPass final : public RenderPass
{
public:
    static constexpr std::string_view kType = "GradientDomainMLT";

    explicit GdMltPass(rhi::ComPtr<rhi::IDevice> device, bool accumulate);
    RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults) override;
    void                 compile(RenderContext* context, const CompileData& compileData) override;
    void                 setScene(GpuScene* scene) override;
    void                 onSceneUpdates(RenderContext* context, SceneUpdateFlags updates) override;
    void                 execute(RenderContext* context, const RenderData& renderData) override;

private:
    static bool
    drawSettings(Gui::Widgets& widgets, GdMltSettings& edited, const GdMltPass& pass, const PassEditorContext& context);
    void onSettingsChanged(const GdMltSettings& previous);
    void bindSampling(ShaderBinder& var, const RenderData& data) const;
    void bootstrap(RenderContext* context, const RenderData& data, rhi::IAccelerationStructure* tlas);

    GdMltSettings  settings;
    ComputeProgram bootstrapProgram;
    ComputeProgram scanProgram;
    ComputeProgram initializeProgram;
    ComputeProgram mutateProgram;
    ComputeProgram directProgram;
    ComputeProgram resolveProgram;
    ComputeProgram normalizeProgram;
    uint32_t       frameIndex = 0;
    bool           accumulate;
    bool           optionsChanged = false;
};
