#pragma once

#include "algorithms/gdmlt/GdMltSettings.h"
#include "render/graph/RenderPass.h"
#include "render/resources/ComputeProgram.h"

class GradientReconstructionPass final : public RenderPass
{
public:
    explicit GradientReconstructionPass(rhi::ComPtr<rhi::IDevice> device);
    RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults) override;
    void                 compile(RenderContext* context, const CompileData& compileData) override;
    void                 execute(RenderContext* context, const RenderData& data) override;

private:
    static bool drawSettings(
        Gui::Widgets&                     widgets,
        GdMltSettings&                    edited,
        const GradientReconstructionPass& pass,
        const PassEditorContext&          context
    );

    GdMltSettings  settings;
    ComputeProgram initializeProgram;
    ComputeProgram weightsProgram;
    ComputeProgram solveProgram;
    ComputeProgram composeProgram;
};
