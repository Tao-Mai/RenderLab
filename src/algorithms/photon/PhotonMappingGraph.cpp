#include "algorithms/photon/PhotonMappingGraph.h"

#include "algorithms/photon/PhotonMappingPass.h"
#include "algorithms/shared/AlgorithmGraph.h"
#include "render/impl/passes/vbuffer/VBufferPass.h"

std::shared_ptr<RenderGraph>
buildPhotonMappingGraph(rhi::ComPtr<rhi::IDevice> device, const GraphParameters& parameters)
{
    auto graph = std::make_shared<RenderGraph>(device, std::string{PhotonMappingPass::kType});
    const auto settings = graph->bindSettings<SampleOutputSettings>(parameters);

    graph->addPass(std::make_shared<VBufferPass>(device), "vbuffer");
    graph->addPass(std::make_shared<PhotonMappingPass>(device), "photonMapping");

    addSampleOutput(*graph, settings, "photonMapping.color");

    return graph;
}
