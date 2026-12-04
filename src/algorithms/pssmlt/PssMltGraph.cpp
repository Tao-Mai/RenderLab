#include "algorithms/pssmlt/PssMltGraph.h"

#include "algorithms/pssmlt/PssMltPass.h"
#include "algorithms/shared/AlgorithmGraph.h"
#include "render/graph/RenderGraph.h"
#include "render/impl/passes/vbuffer/VBufferPass.h"

std::shared_ptr<RenderGraph> buildPssMltGraph(rhi::ComPtr<rhi::IDevice> device, const GraphParameters& parameters)
{
    auto graph = std::make_shared<RenderGraph>(device, std::string{PssMltPass::kType});
    const auto settings = graph->bindSettings<DisplayOutputSettings>(parameters);

    graph->addPass(std::make_shared<PssMltPass>(device), "pssMlt");
    graph->addPass(std::make_shared<VBufferPass>(device), "vbuffer");

    // PSSMLT averages fully normalized frame estimates inside its own pass.
    addDisplayOutput(*graph, settings, "pssMlt.color");

    return graph;
}
