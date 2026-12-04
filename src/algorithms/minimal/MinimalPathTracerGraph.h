#pragma once

#include <memory>
#include <slang-rhi.h>

class RenderGraph;
class GraphParameters;

[[nodiscard]] std::shared_ptr<RenderGraph>
buildMinimalPathTracerGraph(rhi::ComPtr<rhi::IDevice> device, const GraphParameters& parameters);
