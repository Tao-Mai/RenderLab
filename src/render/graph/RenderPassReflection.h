#pragma once

#include <slang-rhi.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

class RenderPassReflection
{
public:
    using ResourceDesc = std::variant<rhi::TextureDesc, rhi::BufferDesc>;

    enum class Visibility : uint32_t
    {
        Input    = 1,
        Output   = 2,
        Internal = 4,
    };

    enum class TextureMatch : uint32_t
    {
        None   = 0,
        Extent = 1,
        Format = 2,
    };

    struct Field
    {
        std::string name;
        ResourceDesc resource;
        Visibility visibility;
        bool optional = false;
        // An empty matchInput selects the graph defaults for the requested texture properties.
        std::string matchInput{};
        TextureMatch textureMatch = TextureMatch::None;
    };

    RenderPassReflection() = default;
    explicit RenderPassReflection(std::span<const Field> fields);

    void addTextureInput(
        std::string       name,
        rhi::Format       format     = rhi::Format::Undefined,
        rhi::TextureUsage extraUsage = rhi::TextureUsage::None
    );
    void addColorOutput(
        std::string       name,
        rhi::Format       format     = rhi::Format::RGBA32Float,
        rhi::TextureUsage extraUsage = rhi::TextureUsage::None
    );
    void addStorageTexture(
        std::string       name,
        rhi::Format       format     = rhi::Format::RGBA32Float,
        rhi::TextureUsage extraUsage = rhi::TextureUsage::ShaderResource
    );
    void addBuffer(
        std::string      name,
        size_t           elementCount,
        uint32_t         elementStride,
        rhi::BufferUsage usage = rhi::BufferUsage::UnorderedAccess | rhi::BufferUsage::ShaderResource
    );
    void applyGraphTextureProperties(rhi::Extent3D extent, rhi::Format format);

    [[nodiscard]] std::span<const Field> fields() const { return ports; }
    [[nodiscard]] const Field* getField(std::string_view name) const;

private:
    void addExtentTexture(std::string name, rhi::Format format, rhi::TextureUsage extraUsage, Visibility visibility);

    std::vector<Field> ports;
};

SLANG_RHI_ENUM_CLASS_OPERATORS(RenderPassReflection::Visibility);
SLANG_RHI_ENUM_CLASS_OPERATORS(RenderPassReflection::TextureMatch);
