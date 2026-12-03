#include "algorithms/pssmlt/PssMltGraph.h"

#include "algorithms/pssmlt/PssMltPass.h"
#include "algorithms/shared/AlgorithmGraph.h"
#include "render/graph/RenderGraph.h"
#include "render/impl/passes/vbuffer/VBufferPass.h"

std::shared_ptr<RenderGraph> buildPssMltGraph(rhi::ComPtr<rhi::IDevice> device, const RenderGraphSettings& settings)
{
    auto graph = std::make_shared<RenderGraph>(device, std::string{PssMltPass::kType});
    graph->addPass(std::make_shared<PssMltPass>(device, settings.accumulate), "pssMlt");
    graph->addPass(std::make_shared<VBufferPass>(device), "vbuffer");

    // PSSMLT averages fully normalized frame estimates inside its own pass.
    auto outputSettings       = settings;
    outputSettings.accumulate = false;
    addAlgorithmOutput(*graph, device, outputSettings, "pssMlt.color", "vbuffer.hit");

    return graph;
}
