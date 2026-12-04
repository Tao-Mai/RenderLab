#include "algorithms/bdpt/BdptGraph.h"

#include "algorithms/bdpt/BdptPass.h"
#include "algorithms/shared/AlgorithmGraph.h"
#include "render/impl/passes/vbuffer/VBufferPass.h"

std::shared_ptr<RenderGraph> buildBdptGraph(rhi::ComPtr<rhi::IDevice> device, const GraphParameters& parameters)
{
    auto graph = std::make_shared<RenderGraph>(device, std::string{BdptPass::kType});
    const auto settings = graph->bindSettings<SampleOutputSettings>(parameters);

    graph->addPass(std::make_shared<VBufferPass>(device), "vbuffer");
    graph->addPass(std::make_shared<BdptPass>(device), "bdpt");

    addSampleOutput(*graph, settings, "bdpt.color");

    return graph;
}
