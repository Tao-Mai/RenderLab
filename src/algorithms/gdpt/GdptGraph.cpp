#include "algorithms/gdpt/GdptGraph.h"

#include "algorithms/gdpt/GdptPass.h"
#include "algorithms/shared/AlgorithmGraph.h"
#include "algorithms/shared/gradient_reconstruction/GradientReconstructionPass.h"
#include "render/impl/passes/vbuffer/VBufferPass.h"

std::shared_ptr<RenderGraph> buildGdptGraph(rhi::ComPtr<rhi::IDevice> device, const GraphParameters& parameters)
{
    auto graph = std::make_shared<RenderGraph>(device, std::string{GdptPass::kType});
    const auto settings = graph->bindSettings<DisplayOutputSettings>(parameters);

    graph->addPass(std::make_shared<VBufferPass>(device), "vbuffer");
    graph->addPass(std::make_shared<GdptPass>(device), "gdpt");
    graph->addPass(std::make_shared<GradientReconstructionPass>(device), "reconstruct");
    for (const auto* name : {"primal", "gradientX", "gradientY", "direct"})
        graph->addEdge(std::string{"gdpt."} + name, std::string{"reconstruct."} + name);

    // Reconstruct the accumulated primal and gradients once per frame.
    addDisplayOutput(*graph, settings, "reconstruct.color");

    return graph;
}
