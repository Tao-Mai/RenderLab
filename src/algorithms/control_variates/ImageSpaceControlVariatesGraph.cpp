#include "algorithms/control_variates/ImageSpaceControlVariatesGraph.h"

#include "algorithms/control_variates/ImageSpaceControlVariatesPass.h"
#include "algorithms/shared/AlgorithmGraph.h"
#include "render/impl/passes/vbuffer/VBufferPass.h"

std::shared_ptr<RenderGraph>
buildImageSpaceControlVariatesGraph(rhi::ComPtr<rhi::IDevice> device, const GraphParameters& parameters)
{
    auto graph = std::make_shared<RenderGraph>(device, std::string{ImageSpaceControlVariatesPass::kType});
    const auto settings = graph->bindSettings<DisplayOutputSettings>(parameters);

    graph->addPass(std::make_shared<VBufferPass>(device), "vbuffer");
    graph->addPass(std::make_shared<ImageSpaceControlVariatesPass>(device), "controlVariates");

    addDisplayOutput(*graph, settings, "controlVariates.color");

    return graph;
}
