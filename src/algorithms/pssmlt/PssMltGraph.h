#pragma once

#include <memory>
#include <slang-rhi.h>

class RenderGraph;
struct RenderGraphSettings;

[[nodiscard]] std::shared_ptr<RenderGraph>
buildPssMltGraph(rhi::ComPtr<rhi::IDevice> device, const RenderGraphSettings& settings);
