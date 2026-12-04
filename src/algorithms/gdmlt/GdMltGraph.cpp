#include "algorithms/gdmlt/GdMltGraph.h"

#include "algorithms/gdmlt/GdMltPass.h"
#include "algorithms/shared/AlgorithmGraph.h"
#include "algorithms/shared/gradient_reconstruction/GradientReconstructionPass.h"
#include "render/graph/RenderGraph.h"
#include "render/impl/passes/vbuffer/VBufferPass.h"

std::shared_ptr<RenderGraph> buildGdMltGraph(rhi::ComPtr<rhi::IDevice> device, const GraphParameters& parameters)
{
    const RenderPass::SettingsBinding reconstructionBinding{
        .key = "gdMlt",
        .apply =
            [](RenderPass& pass, const RenderPassOptions& options)
        {
            auto&      solver = static_cast<GradientReconstructionPass&>(pass);
            const auto edited = options.get<GdMltSettings>(pass.getSettingsBinding().key);
            solver.setSettings(*edited.solverSettings);
        },
        .drawEditor =
            [](const RenderPass& pass, Gui::Widgets& widgets, RenderPassOptions& options)
        {
            const auto key    = pass.getSettingsBinding().key;
            auto       edited = options.get<GdMltSettings>(key);
            if (GradientReconstructionPass::drawSolverControls(widgets, *edited.solverSettings))
                options.set(key, edited);
        },
    };

    auto graph = std::make_shared<RenderGraph>(device, std::string{GdMltPass::kType});
    const auto settings = graph->bindSettings<DisplayOutputSettings>(parameters);

    graph->addPass(std::make_shared<VBufferPass>(device), "vbuffer");
    graph->addPass(std::make_shared<GdMltPass>(device), "gdMlt");
    auto reconstruction = std::make_shared<GradientReconstructionPass>(device, reconstructionBinding);
    reconstruction->setSettings(*GdMltSettings{}.solverSettings);
    graph->addPass(std::move(reconstruction), "reconstruct");
    for (const auto* name : {"primal", "gradientX", "gradientY", "direct"})
        graph->addEdge(std::string{"gdMlt."} + name, std::string{"reconstruct."} + name);

    // Accumulate the primal and signed gradients before reconstruction. Averaging
    // progressively reconstructed frames would repeatedly count earlier samples.
    addDisplayOutput(*graph, settings, "reconstruct.color");

    return graph;
}
