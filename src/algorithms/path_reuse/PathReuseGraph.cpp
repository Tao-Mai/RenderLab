#include "algorithms/path_reuse/PathReuseGraph.h"

#include "algorithms/path_reuse/PathReusePass.h"
#include "algorithms/shared/AlgorithmGraph.h"
#include "render/impl/passes/vbuffer/VBufferPass.h"

std::shared_ptr<RenderGraph> buildPathReuseGraph(rhi::ComPtr<rhi::IDevice> device, const GraphParameters& parameters)
{
    auto graph = std::make_shared<RenderGraph>(device, std::string{PathReusePass::kType});
    const auto settings = graph->bindSettings<SampleOutputSettings>(parameters);

    graph->addPass(std::make_shared<VBufferPass>(device), "vbuffer");
    graph->addPass(std::make_shared<PathReusePass>(device), "pathReuse");
    graph->addEdge("vbuffer.hit", "pathReuse.vbuffer");

    addSampleOutput(*graph, settings, "pathReuse.color");

    return graph;
}
