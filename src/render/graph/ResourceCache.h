#pragma once

#include <slang-rhi.h>
#include <glm/vec2.hpp>

#include "render/graph/RenderPassReflection.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class ResourceCache
{
public:
    using ResourceDesc = RenderPassReflection::ResourceDesc;
    using Ports        = std::vector<std::pair<std::string, size_t>>;

    struct DefaultProperties
    {
        glm::uvec2  dims{0};
        rhi::Format format = rhi::Format::Undefined;

        bool operator==(const DefaultProperties&) const = default;
    };

    size_t addResource(std::string name, const ResourceDesc& desc);
    void   connect(std::string name, std::string_view sourceName, const ResourceDesc& desc);
    void   matchTexture(
        size_t target, size_t source, RenderPassReflection::TextureMatch match, const DefaultProperties& defaults
    );
    void applyTextureDefaults(const DefaultProperties& defaults);
    void markOutput(std::string_view name);
    void allocateResources(rhi::IDevice& device);

    [[nodiscard]] std::optional<size_t> findSlot(std::string_view name) const;
    [[nodiscard]] const ResourceDesc&   description(size_t slot) const { return slots[slot].resourceDesc; }
    [[nodiscard]] rhi::IResource*       resource(size_t slot) const { return slots[slot].resource; }

private:
    struct Slot
    {
        ResourceDesc                resourceDesc;
        rhi::ComPtr<rhi::IResource> resource;
        std::string                 name;
    };

    std::map<std::string, size_t, std::less<>> indices;
    std::vector<Slot>                          slots;
};
