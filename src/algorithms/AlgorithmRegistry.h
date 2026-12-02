#pragma once

#include "core/Config.h"

#include <slang-rhi.h>

#include <memory>

class RenderGraph;

std::shared_ptr<RenderGraph> buildAlgorithmGraph(
    RenderGraphType type, rhi::ComPtr<rhi::IDevice> device, const RenderGraphSettings& settings
);
