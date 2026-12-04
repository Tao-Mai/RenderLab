#include "algorithms/minimal/MinimalPathTracerGraph.h"

#include "algorithms/minimal/MinimalPathTracerPass.h"
#include "algorithms/shared/AlgorithmGraph.h"
#include "render/impl/passes/vbuffer/VBufferPass.h"

std::shared_ptr<RenderGraph>
buildMinimalPathTracerGraph(rhi::ComPtr<rhi::IDevice> device, const GraphParameters& parameters)
{
    auto graph = std::make_shared<RenderGraph>(device, std::string{MinimalPathTracerPass::kType});
    const auto settings = graph->bindSettings<SampleOutputSettings>(parameters);

    graph->addPass(std::make_shared<VBufferPass>(device), "vbuffer");
    graph->addPass(std::make_shared<MinimalPathTracerPass>(device), "pathTracer");
    graph->addEdge("vbuffer.hit", "pathTracer.vbuffer");

    addSampleOutput(*graph, settings, "pathTracer.color");

    return graph;
}
