#include "render/graph/ResourceCache.h"

#include "core/Logger.h"
#include "render/RhiUtils.h"

#include <utility>

namespace
{
void mergeResourceDesc(
    ResourceCache::ResourceDesc&       source,
    const ResourceCache::ResourceDesc& target,
    std::string_view                   sourceName,
    std::string_view                   targetName
)
{
    const auto requireCompatible = [&](bool compatible, const char* property)
    {
        CHECK(compatible, "cannot connect '{}' to '{}': incompatible {}", sourceName, targetName, property);
    };
    requireCompatible(source.index() == target.index(), "resource types");

    const auto merge = [&]<class T>(T& value, T requirement, const char* property)
    {
        if (requirement == T{})
            return;

        requireCompatible(value == requirement || value == T{}, property);
        value = requirement;
    };

    if (auto* buffer = std::get_if<rhi::BufferDesc>(&source))
    {
        const auto& input = std::get<rhi::BufferDesc>(target);
        merge(buffer->size, input.size, "buffer size");
        merge(buffer->elementSize, input.elementSize, "element size");
        merge(buffer->format, input.format, "buffer format");
        buffer->usage |= input.usage;

        return;
    }

    auto&       texture = std::get<rhi::TextureDesc>(source);
    const auto& input   = std::get<rhi::TextureDesc>(target);
    requireCompatible(texture.type == input.type, "texture types");
    merge(texture.size.width, input.size.width, "width");
    merge(texture.size.height, input.size.height, "height");
    merge(texture.size.depth, input.size.depth, "depth");
    merge(texture.format, input.format, "texture format");
    merge(texture.sampleCount, input.sampleCount, "sample count");
    merge(texture.sampleQuality, input.sampleQuality, "sample quality");
    merge(texture.mipCount, input.mipCount, "mip count");
    merge(texture.arrayLength, input.arrayLength, "array length");
    texture.usage |= input.usage;
}

void fillTextureDefaults(rhi::TextureDesc& texture, const ResourceCache::DefaultProperties& defaults)
{
    texture.size.width  = texture.size.width ? texture.size.width : defaults.dims.x;
    texture.size.height = texture.size.height ? texture.size.height : defaults.dims.y;
    texture.format      = texture.format == rhi::Format::Undefined ? defaults.format : texture.format;
}
}  // namespace

size_t ResourceCache::addResource(std::string name, const ResourceDesc& desc)
{
    const auto index = slots.size();
    indices.emplace(name, index);
    slots.push_back({desc, {}, std::move(name)});

    return index;
}

void ResourceCache::connect(std::string name, std::string_view sourceName, const ResourceDesc& desc)
{
    const auto index = *findSlot(sourceName);
    auto&      slot  = slots[index];
    mergeResourceDesc(slot.resourceDesc, desc, sourceName, name);
    indices.emplace(std::move(name), index);
}

void ResourceCache::matchTexture(
    size_t target, size_t source, RenderPassReflection::TextureMatch match, const DefaultProperties& defaults
)
{
    using TextureMatch = RenderPassReflection::TextureMatch;

    auto& slot         = slots[target];
    auto  texture      = std::get<rhi::TextureDesc>(slots[source].resourceDesc);
    auto  requirements = std::get<rhi::TextureDesc>(slot.resourceDesc);
    fillTextureDefaults(texture, defaults);
    if (is_set(match, TextureMatch::Extent))
    {
        requirements.size.width  = texture.size.width;
        requirements.size.height = texture.size.height;
    }
    if (is_set(match, TextureMatch::Format))
        requirements.format = texture.format;

    mergeResourceDesc(slot.resourceDesc, requirements, slots[source].name, slot.name);
}

void ResourceCache::markOutput(std::string_view name)
{
    auto& slot = slots[*findSlot(name)];
    if (auto* texture = std::get_if<rhi::TextureDesc>(&slot.resourceDesc))
        texture->usage |= rhi::TextureUsage::ShaderResource;
}

void ResourceCache::applyTextureDefaults(const DefaultProperties& defaults)
{
    for (auto& slot : slots)
        if (auto* texture = std::get_if<rhi::TextureDesc>(&slot.resourceDesc))
            fillTextureDefaults(*texture, defaults);
}

void ResourceCache::allocateResources(rhi::IDevice& device)
{
    for (auto& slot : slots)
    {
        if (const auto* buffer = std::get_if<rhi::BufferDesc>(&slot.resourceDesc))
        {
            auto desc = *buffer;
            CHECK(desc.size, "graph buffer '{}' requires a size", slot.name);
            desc.label = slot.name.c_str();
            desc.usage |= rhi::BufferUsage::CopySource | rhi::BufferUsage::CopyDestination;
            if (rhi::is_set(desc.usage, rhi::BufferUsage::UnorderedAccess))
                desc.usage |= rhi::BufferUsage::ShaderResource;

            rhi::ComPtr<rhi::IBuffer> resource;
            rhiCheck(device.createBuffer(desc, nullptr, resource.writeRef()));
            slot.resource = resource.get();
            continue;
        }

        auto desc = std::get<rhi::TextureDesc>(slot.resourceDesc);
        CHECK(
            desc.size.width && desc.size.height && desc.format != rhi::Format::Undefined,
            "invalid graph texture '{}'",
            slot.name
        );
        desc.label = slot.name.c_str();
        desc.usage |= rhi::TextureUsage::CopySource | rhi::TextureUsage::CopyDestination;
        rhi::ComPtr<rhi::ITexture> resource;
        rhiCheck(device.createTexture(desc, nullptr, resource.writeRef()));
        slot.resource = resource.get();
    }
}

std::optional<size_t> ResourceCache::findSlot(std::string_view name) const
{
    const auto found = indices.find(name);
    if (found != indices.end())
        return found->second;

    return std::nullopt;
}
