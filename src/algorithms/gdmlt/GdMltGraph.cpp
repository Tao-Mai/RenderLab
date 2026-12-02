#include "algorithms/gdmlt/GdMltGraph.h"

#include "algorithms/gdmlt/GdMltPass.h"
#include "algorithms/gdmlt/GradientReconstructionPass.h"
#include "algorithms/shared/AlgorithmGraph.h"
#include "render/graph/RenderGraph.h"
#include "render/impl/passes/vbuffer/VBufferPass.h"

std::shared_ptr<RenderGraph> buildGdMltGraph(rhi::ComPtr<rhi::IDevice> device, const RenderGraphSettings& settings)
{
    auto graph = std::make_shared<RenderGraph>(device, std::string{GdMltPass::kType});
    graph->addPass(std::make_shared<VBufferPass>(device), "vbuffer");
    graph->addPass(std::make_shared<GdMltPass>(device, settings.accumulate), "gdMlt");
    graph->addPass(std::make_shared<GradientReconstructionPass>(device), "reconstruct");
    for (const auto* name : {"primal", "gradientX", "gradientY", "direct"})
        graph->addEdge(std::string{"gdMlt."} + name, std::string{"reconstruct."} + name);

    // Accumulate the primal and signed gradients before reconstruction. Averaging
    // progressively reconstructed frames would repeatedly count earlier samples.
    auto outputSettings       = settings;
    outputSettings.accumulate = false;
    addAlgorithmOutput(*graph, device, outputSettings, "reconstruct.color", "vbuffer.hit");

    return graph;
}
