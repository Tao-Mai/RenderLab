#pragma once

#include "core/Config.h"
#include "render/graph/RenderGraph.h"
#include "render/impl/passes/vbuffer/VBufferPass.h"

#include <slang-rhi.h>

#include <memory>
#include <string>
#include <string_view>

struct AlgorithmGraphOptions
{
    std::string_view passName;
    bool             usesVBuffer        = false;
    bool             internalAccumulate = false;
};

void addAlgorithmOutput(
    RenderGraph&               graph,
    rhi::ComPtr<rhi::IDevice>  device,
    const RenderGraphSettings& settings,
    std::string                color,
    std::string_view           vbuffer
);

template <class Pass>
std::shared_ptr<RenderGraph> buildSinglePassAlgorithmGraph(
    rhi::ComPtr<rhi::IDevice> device, const RenderGraphSettings& settings, AlgorithmGraphOptions options
)
{
    auto graph = std::make_shared<RenderGraph>(device, std::string{Pass::kType});
    graph->addPass(std::make_shared<VBufferPass>(device), "vbuffer");

    const std::string passName{options.passName};
    if constexpr (requires { Pass(device, settings.accumulate); })
        graph->addPass(std::make_shared<Pass>(device, settings.accumulate), passName);
    else
        graph->addPass(std::make_shared<Pass>(device), passName);

    if (options.usesVBuffer)
        graph->addEdge("vbuffer.hit", passName + ".vbuffer");

    auto outputSettings = settings;
    if (options.internalAccumulate)
        outputSettings.accumulate = false;
    addAlgorithmOutput(*graph, device, outputSettings, passName + ".color", "vbuffer.hit");

    return graph;
}
