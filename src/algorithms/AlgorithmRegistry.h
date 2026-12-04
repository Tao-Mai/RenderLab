#pragma once

#include "render/RenderConfig.h"

#include <memory>
#include <slang-rhi.h>
#include <span>
#include <string_view>

class RenderGraph;

struct AlgorithmGraph
{
    std::string_view id;
    const char*      label;
    std::shared_ptr<RenderGraph> (*build)(rhi::ComPtr<rhi::IDevice>, const GraphParameters&);
};

[[nodiscard]] std::span<const AlgorithmGraph> algorithmGraphs();
[[nodiscard]] const AlgorithmGraph*           findAlgorithmGraph(std::string_view id);
