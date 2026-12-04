#pragma once

#include <glm/vec2.hpp>
#include <slang-rhi.h>
#include "core/Logger.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <source_location>
#include <span>
#include <utility>

struct DispatchExtent
{
    rhi::Extent3D value{1, 1, 1};

    constexpr DispatchExtent(rhi::Extent3D extent) : value(extent) {}
    constexpr DispatchExtent(glm::uvec2 dims) : value{dims.x, dims.y, 1} {}
    constexpr DispatchExtent(uint32_t width, uint32_t height, uint32_t depth = 1) : value{width, height, depth} {}
};

inline void rhiCheck(SlangResult result, const std::source_location& location = std::source_location::current())
{
    if (SLANG_FAILED(result))
        logger::detail::checkFail(
            location.file_name(),
            static_cast<int>(location.line()),
            "SLANG_SUCCEEDED(result)",
            "slang-rhi failed: {:#x} in {}",
            static_cast<uint32_t>(result),
            location.function_name()
        );
}

[[nodiscard]] inline rhi::ComPtr<rhi::IBuffer> createBuffer(
    rhi::IDevice& device, uint64_t size, rhi::BufferUsage usage, const void* initialData = nullptr
)
{
    rhi::BufferDesc desc;
    desc.size  = size;
    desc.usage = usage;

    rhi::ComPtr<rhi::IBuffer> buffer;
    rhiCheck(device.createBuffer(desc, initialData, buffer.writeRef()));

    return buffer;
}

inline bool ensureBufferCapacity(rhi::IDevice& device, rhi::ComPtr<rhi::IBuffer>& buffer, uint64_t minimumSize)
{
    auto desc = buffer->getDesc();
    if (desc.size >= minimumSize)
        return false;

    desc.size = std::max(minimumSize, desc.size * 2);
    rhi::ComPtr<rhi::IBuffer> replacement;
    rhiCheck(device.createBuffer(desc, nullptr, replacement.writeRef()));
    buffer = std::move(replacement);

    return true;
}

inline bool uploadBuffer(
    rhi::IDevice&              device,
    rhi::ICommandEncoder&      commands,
    rhi::ComPtr<rhi::IBuffer>& buffer,
    std::span<const std::byte> bytes,
    rhi::BufferUsage           usage = rhi::BufferUsage::ShaderResource | rhi::BufferUsage::CopyDestination
)
{
    bool recreated = false;
    if (buffer)
        recreated = ensureBufferCapacity(device, buffer, bytes.size());
    else
    {
        buffer    = createBuffer(device, bytes.size(), usage);
        recreated = true;
    }

    rhiCheck(commands.uploadBufferData(buffer, 0, bytes.size(), bytes.data()));

    return recreated;
}

template <class T>
[[nodiscard]] inline rhi::ComPtr<T> queryResource(rhi::IResource* resource)
{
    rhi::ComPtr<T> typed;
    if (resource &&
        SLANG_SUCCEEDED(resource->queryInterface(T::getTypeGuid(), reinterpret_cast<void**>(typed.writeRef()))))
        return typed;

    return {};
}

[[nodiscard]] inline rhi::Extent3D dispatchGroups(rhi::IComputePipeline* pipeline, rhi::Extent3D threads)
{
    SlangUInt groupSize[3];
    pipeline->getProgram()->getSlangComponentType()->getLayout()->getEntryPointByIndex(0)->getComputeThreadGroupSize(
        3, groupSize
    );

    return {
        uint32_t((threads.width + groupSize[0] - 1) / groupSize[0]),
        uint32_t((threads.height + groupSize[1] - 1) / groupSize[1]),
        uint32_t((threads.depth + groupSize[2] - 1) / groupSize[2]),
    };
}

[[nodiscard]] inline rhi::RenderState viewportState(rhi::Viewport viewport)
{
    const rhi::ScissorRect scissor{
        uint32_t(viewport.originX),
        uint32_t(viewport.originY),
        uint32_t(viewport.originX + viewport.extentX),
        uint32_t(viewport.originY + viewport.extentY),
    };

    return {
        .viewports        = {viewport},
        .viewportCount    = 1,
        .scissorRects     = {scissor},
        .scissorRectCount = 1,
    };
}

[[nodiscard]] inline rhi::RenderState fullscreenState(rhi::Extent3D size)
{
    return viewportState(rhi::Viewport::fromSize(float(size.width), float(size.height)));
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
