#include "algorithms/restir/PT/RestirPtGraph.h"

#include "algorithms/restir/PT/RestirPtPass.h"
#include "algorithms/restir/RestirPathTracerPass.h"
#include "algorithms/shared/AlgorithmGraph.h"
#include "render/impl/passes/vbuffer/VBufferPass.h"

std::shared_ptr<RenderGraph> buildRestirPtGraph(rhi::ComPtr<rhi::IDevice> device, const GraphParameters& parameters)
{
    auto graph = std::make_shared<RenderGraph>(device, "ReSTIR PT");
    const auto settings = graph->bindSettings<SampleOutputSettings>(parameters);

    graph->addPass(std::make_shared<VBufferPass>(device), "vbuffer");
    graph->addPass(std::make_shared<RestirPathTracerPass>(device), "direct");
    graph->addPass(std::make_shared<RestirPtPass>(device), "restirPT");
    graph->addEdge("vbuffer.hit", "direct.vbuffer");
    graph->addEdge("vbuffer.hit", "restirPT.vbuffer");
    graph->addEdge("direct.color", "restirPT.directColor");

    addSampleOutput(*graph, settings, "restirPT.color");

    return graph;
}
