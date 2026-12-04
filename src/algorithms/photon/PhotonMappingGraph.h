#pragma once

#include <memory>
#include <slang-rhi.h>

class RenderGraph;
class GraphParameters;

[[nodiscard]] std::shared_ptr<RenderGraph>
buildPhotonMappingGraph(rhi::ComPtr<rhi::IDevice> device, const GraphParameters& parameters);
