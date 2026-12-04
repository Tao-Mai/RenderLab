#pragma once

#include <memory>
#include <slang-rhi.h>

class RenderGraph;
class GraphParameters;

[[nodiscard]] std::shared_ptr<RenderGraph>
buildImageSpaceControlVariatesGraph(rhi::ComPtr<rhi::IDevice> device, const GraphParameters& parameters);
