#pragma once

#include "algorithms/shared/gradient_reconstruction/GradientReconstructionSettings.h"
#include "render/graph/RenderPass.h"
#include "render/resources/ComputeProgram.h"

class GradientReconstructionPass final : public RenderPass
{
public:
    explicit GradientReconstructionPass(rhi::ComPtr<rhi::IDevice> device);
    GradientReconstructionPass(rhi::ComPtr<rhi::IDevice> device, SettingsBinding settingsBinding);

    RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults) override;
    void                 compile(RenderContext* context, const CompileData& compileData) override;
    void                 execute(RenderContext* context, const RenderData& data) override;

    void        setSettings(const GradientReconstructionSettings& nextSettings);
    static bool drawSolverControls(Gui::Widgets& widgets, GradientReconstructionSettings& edited);

private:
    static bool drawSettings(
        Gui::Widgets&                     widgets,
        GradientReconstructionSettings&   edited,
        const GradientReconstructionPass& pass
    );

    GradientReconstructionSettings settings;
    ComputeProgram                 initializeProgram;
    ComputeProgram                 weightsProgram;
    ComputeProgram                 solveProgram;
    ComputeProgram                 composeProgram;
};
