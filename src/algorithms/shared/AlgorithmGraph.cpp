#include "algorithms/shared/AlgorithmGraph.h"

#include "render/impl/passes/accumulate/AccumulatePass.h"
#include "render/impl/passes/debug/DebugPass.h"
#include "render/impl/postprocess/ExposurePass/ExposurePass.h"
#include "render/impl/postprocess/FalcorPostProcess/FalcorPostProcess.h"
#include "render/impl/postprocess/ToneMappingPass/ToneMappingPass.h"
#include "render/impl/postprocess/bloom/Bloom.h"

bool DisplayOutputSettings::renderUI(Gui::Widgets& widgets)
{
    bool changed = widgets.checkbox("Enable HDR", hdr);
    if (hdr)
    {
        changed |= widgets.dropdown("Post process", postProcess, {"RenderLab", "Falcor"});
        if (postProcess == PostProcessPipeline::RenderLab)
            changed |= widgets.checkbox("Enable bloom", bloom);
    }

    return changed;
}

bool SampleOutputSettings::renderUI(Gui::Widgets& widgets)
{
    bool changed = widgets.checkbox("Enable accumulation", accumulate);
    changed |= display.renderUI(widgets);

    return changed;
}

void addSampleOutput(RenderGraph& graph, const SampleOutputSettings& settings, std::string_view color)
{
    if (settings.accumulate)
    {
        graph.addPass(std::make_shared<AccumulatePass>(graph.getDevice()), "accumulate");
        graph.addEdge(color, "accumulate.source");
        color = "accumulate.color";
    }

    addDisplayOutput(graph, settings.display, color);
}

void addDisplayOutput(RenderGraph& graph, const DisplayOutputSettings& settings, std::string_view color)
{
    const auto& device = graph.getDevice();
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
    graph.addEdge("vbuffer.hit", "debug.vbuffer");
    graph.markOutput("debug.color");
}
