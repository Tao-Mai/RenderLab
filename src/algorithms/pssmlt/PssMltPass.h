#pragma once

#include "algorithms/pssmlt/PssMltSettings.h"
#include "render/graph/RenderPass.h"
#include "render/resources/ComputeProgram.h"

class PssMltPass final : public RenderPass
{
public:
    static constexpr std::string_view kType = "PrimarySampleSpaceMLT";

    explicit PssMltPass(rhi::ComPtr<rhi::IDevice> device, bool accumulate);
    RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults) override;
    void                 compile(RenderContext* context, const CompileData& compileData) override;
    void                 setScene(GpuScene* nextScene) override;
    void                 onSceneUpdates(RenderContext* context, SceneUpdateFlags updates) override;
    void                 execute(RenderContext* context, const RenderData& renderData) override;

private:
    static bool drawSettings(
        Gui::Widgets& widgets, PssMltSettings& edited, const PssMltPass& pass, const PassEditorContext& context
    );
    void onSettingsChanged(const PssMltSettings& previous);
    void bindSampling(ShaderBinder& var, const RenderData& data) const;
    void bootstrap(RenderContext* context, const RenderData& data, rhi::IAccelerationStructure* tlas);

    PssMltSettings  settings;
    ComputeProgram bootstrapProgram;
    ComputeProgram scanProgram;
    ComputeProgram initializeProgram;
    ComputeProgram mutateProgram;
    ComputeProgram normalizeProgram;
    ComputeProgram resolveProgram;
    uint32_t       frameIndex     = 0;
    bool           accumulate;
    bool           optionsChanged = false;
};
