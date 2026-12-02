#pragma once

#include <algorithm>
#include <cstdint>
#include <source_location>
#include <slang-rhi.h>
#include <utility>

#include "core/Logger.h"

inline void rhiCheck(SlangResult result, const std::source_location& location = std::source_location::current())
{
    if (SLANG_FAILED(result))
        logger::detail::checkFail(
            location.file_name(), static_cast<int>(location.line()), "SLANG_SUCCEEDED(result)",
            "slang-rhi failed: {:#x} in {}", static_cast<uint32_t>(result), location.function_name());
}

inline void ensureBufferCapacity(rhi::IDevice& device, rhi::ComPtr<rhi::IBuffer>& buffer, uint64_t minimumSize)
{
    auto desc = buffer->getDesc();
    if (desc.size >= minimumSize)
        return;

    desc.size = std::max(minimumSize, desc.size * 2);
    rhi::ComPtr<rhi::IBuffer> replacement;
    rhiCheck(device.createBuffer(desc, nullptr, replacement.writeRef()));
    buffer = std::move(replacement);
}

inline void requireRayQuery(rhi::IDevice& device)
{
    CHECK(device.hasFeature(rhi::Feature::RayQuery), "inline ray queries are required");
}

inline void requireStorageFormat(rhi::IDevice& device, rhi::Format format, bool requireLoad = false)
{
    rhi::FormatSupport support;
    rhiCheck(device.getFormatSupport(format, &support));
    CHECK(rhi::is_set(support, rhi::FormatSupport::ShaderUavStore));
    if (requireLoad)
        CHECK(rhi::is_set(support, rhi::FormatSupport::ShaderUavLoad));
}
