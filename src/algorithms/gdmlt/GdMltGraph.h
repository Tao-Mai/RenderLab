#pragma once

#include <memory>
#include <slang-rhi.h>
#include "core/Config.h"

class RenderGraph;

[[nodiscard]] std::shared_ptr<RenderGraph>
buildGdMltGraph(rhi::ComPtr<rhi::IDevice> device, const RenderGraphSettings& settings);
