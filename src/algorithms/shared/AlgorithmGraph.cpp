#include "algorithms/shared/AlgorithmGraph.h"

#include "render/impl/passes/accumulate/AccumulatePass.h"
#include "render/impl/passes/debug/DebugPass.h"
#include "render/impl/postprocess/ExposurePass/ExposurePass.h"
#include "render/impl/postprocess/FalcorPostProcess/FalcorPostProcess.h"
#include "render/impl/postprocess/ToneMappingPass/ToneMappingPass.h"
#include "render/impl/postprocess/bloom/Bloom.h"

void addAlgorithmOutput(
    RenderGraph&               graph,
    rhi::ComPtr<rhi::IDevice>  device,
    const RenderGraphSettings& settings,
    std::string                color,
    std::string_view           vbuffer
)
{
    if (settings.accumulate)
    {
        graph.addPass(std::make_shared<AccumulatePass>(device), "accumulate");
        graph.addEdge(color, "accumulate.source");
        color = "accumulate.color";
    }

    if (settings.hdr)
    {
        if (settings.postProcess == PostProcessPipeline::Falcor)
        {
            graph.addPass(std::make_shared<FalcorPostProcess>(device), "falcor");
            graph.addEdge(color, "falcor.source");
            color = "falcor.color";
        }
        else
        {
            graph.addPass(std::make_shared<ExposurePass>(device), "exposure");
            graph.addEdge(color, "exposure.hdrColor");

            if (settings.bloom)
            {
                graph.addPass(std::make_shared<Bloom>(device), "bloom");
                graph.addEdge(color, "bloom.hdrColor");
                color = "bloom.color";
            }

            graph.addPass(std::make_shared<ToneMappingPass>(device), "toneMapping");
            graph.addEdge(color, "toneMapping.hdrColor");
            graph.addEdge("exposure.state", "toneMapping.exposure");
            color = "toneMapping.color";
        }
    }

    graph.addPass(std::make_shared<DebugPass>(device), "debug");
    graph.addEdge(color, "debug.source");
    graph.addEdge(std::string{vbuffer}, "debug.vbuffer");
    graph.markOutput("debug.color");
}
