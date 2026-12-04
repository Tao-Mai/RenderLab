#include "render/graph/RenderPassReflection.h"

#include <algorithm>
#include <utility>

RenderPassReflection::RenderPassReflection(std::span<const Field> fields) : ports(fields.begin(), fields.end()) {}

void RenderPassReflection::applyGraphTextureProperties(rhi::Extent3D extent, rhi::Format format)
{
    for (auto& port : ports)
    {
        if (!port.matchInput.empty() || port.textureMatch == TextureMatch::None)
            continue;

        auto& texture = std::get<rhi::TextureDesc>(port.resource);
        if (is_set(port.textureMatch, TextureMatch::Extent))
            texture.size = extent;
        if (is_set(port.textureMatch, TextureMatch::Format))
            texture.format = format;
    }
}

void RenderPassReflection::addTextureInput(std::string name, rhi::Format format, rhi::TextureUsage extraUsage)
{
    ports.push_back({
        .name = std::move(name),
        .resource =
            rhi::TextureDesc{
                .size   = {0, 0, 1},
                .format = format,
                .usage  = rhi::TextureUsage::ShaderResource | extraUsage,
            },
        .visibility = Visibility::Input,
    });
}

void RenderPassReflection::addExtentTexture(
    std::string name, rhi::Format format, rhi::TextureUsage extraUsage, Visibility visibility
)
{
    ports.push_back({
        .name = std::move(name),
        .resource =
            rhi::TextureDesc{
                .format = format,
                .usage  = rhi::TextureUsage::UnorderedAccess | extraUsage,
            },
        .visibility   = visibility,
        .textureMatch = TextureMatch::Extent,
    });
}

void RenderPassReflection::addColorOutput(std::string name, rhi::Format format, rhi::TextureUsage extraUsage)
{
    addExtentTexture(std::move(name), format, extraUsage, Visibility::Output);
}

void RenderPassReflection::addStorageTexture(std::string name, rhi::Format format, rhi::TextureUsage extraUsage)
{
    addExtentTexture(std::move(name), format, extraUsage, Visibility::Internal);
}

void RenderPassReflection::addBuffer(
    std::string name, size_t elementCount, uint32_t elementStride, rhi::BufferUsage usage
)
{
    ports.push_back({
        .name = std::move(name),
        .resource =
            rhi::BufferDesc{
                .size        = elementCount * elementStride,
                .elementSize = elementStride,
                .usage       = usage,
            },
        .visibility = Visibility::Internal,
    });
}

const RenderPassReflection::Field* RenderPassReflection::getField(std::string_view name) const
{
    const auto found = std::ranges::find(ports, name, &Field::name);
    return found != ports.end() ? &*found : nullptr;
}
