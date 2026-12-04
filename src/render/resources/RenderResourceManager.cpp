#include "render/resources/RenderResourceManager.h"

#include "asset/AssetManager.h"
#include "render/RhiUtils.h"
#include "render/resources/TextureUpload.h"

#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace
{
rhi::TextureFilteringMode filterMode(bool linear)
{
    return linear ? rhi::TextureFilteringMode::Linear : rhi::TextureFilteringMode::Point;
}

rhi::TextureAddressingMode addressMode(SamplerAsset::AddressMode mode)
{
    switch (mode)
    {
    case SamplerAsset::AddressMode::Repeat: return rhi::TextureAddressingMode::Wrap;
    case SamplerAsset::AddressMode::MirroredRepeat: return rhi::TextureAddressingMode::MirrorRepeat;
    case SamplerAsset::AddressMode::ClampToEdge: return rhi::TextureAddressingMode::ClampToEdge;
    case SamplerAsset::AddressMode::ClampToBorder: return rhi::TextureAddressingMode::ClampToBorder;
    }

    LOG_FATAL("invalid sampler address mode");
}

std::array<float, 4> borderColor(SamplerAsset::BorderColor color)
{
    switch (color)
    {
    case SamplerAsset::BorderColor::FloatTransparentBlack:
    case SamplerAsset::BorderColor::IntTransparentBlack: return {0.0f, 0.0f, 0.0f, 0.0f};
    case SamplerAsset::BorderColor::FloatOpaqueBlack:
    case SamplerAsset::BorderColor::IntOpaqueBlack: return {0.0f, 0.0f, 0.0f, 1.0f};
    case SamplerAsset::BorderColor::FloatOpaqueWhite:
    case SamplerAsset::BorderColor::IntOpaqueWhite: return {1.0f, 1.0f, 1.0f, 1.0f};
    }

    LOG_FATAL("invalid sampler border color");
}
}  // namespace

RenderResourceManager::~RenderResourceManager() = default;

void RenderResourceManager::init(rhi::IDevice& target)
{
    device = &target;
}

void RenderResourceManager::clear()
{
    environmentMaps.clear();
    meshes.clear();
    textures.clear();
    samplers.clear();
}

void RenderResourceManager::shutdown() noexcept
{
    clear();
    device = nullptr;
}

const GpuMesh& RenderResourceManager::mesh(const MeshAsset::ID& id, rhi::ICommandEncoder& commands)
{
    auto& assets = AssetManager::get();
    auto&      versions = meshes[id];
    const auto revision = assets.revision(id);
    if (const auto found = versions.find(revision); found != versions.end())
        return found->second;

    const auto& meshAsset = assets.get(id);
    const auto  geometry  = assets.readGeometry(meshAsset);

    return versions.try_emplace(revision, *device, commands, geometry).first->second;
}

rhi::ITexture* RenderResourceManager::texture(const TextureAsset::ID& id, rhi::ICommandEncoder& commands)
{
    if (const auto found = textures.find(id); found != textures.end())
        return found->second.get();

    auto& assets = AssetManager::get();
    const auto& asset = assets.get<TextureAsset>(id);
    const auto  bytes = assets.readTexture(asset);
    auto        gpu   = uploadTexture(*device, commands, asset, bytes);

    return textures.emplace(id, std::move(gpu)).first->second.get();
}

const GpuEnvironmentMap& RenderResourceManager::environmentMap(
    const EnvironmentMapAsset::ID& id, rhi::ICommandEncoder& commands
)
{
    if (const auto found = environmentMaps.find(id); found != environmentMaps.end())
        return found->second;

    auto& assets = AssetManager::get();
    const auto& environment = assets.get<EnvironmentMapAsset>(id);
    CHECK(
        !environment.radiance.textureID.empty() && !environment.radiance.samplerID.empty(),
        "environment '{}' requires a radiance texture and sampler",
        id
    );

    const auto& radiance = assets.get(environment.radiance.textureID);
    CHECK(radiance.layout == ImageLayout::Cubemap, "environment '{}' requires a radiance cubemap", id);

    GpuEnvironmentMap result;
    rhiCheck(texture(environment.radiance.textureID, commands)->getDefaultView(result.radiance.writeRef()));
    result.radianceSampler = sampler(environment.radiance.samplerID);

    return environmentMaps.emplace(id, std::move(result)).first->second;
}

void GpuEnvironmentMap::bind(const ShaderBinder::Field& field) const
{
    field["envMap"]     = radiance.get();
    field["envSampler"] = radianceSampler;
}

rhi::ISampler* RenderResourceManager::sampler(const SamplerAsset::ID& id)
{
    if (const auto found = samplers.find(id); found != samplers.end())
        return found->second;

    const auto& asset = AssetManager::get().get<SamplerAsset>(id);
    CHECK(
        std::isfinite(asset.mipLodBias) && std::isfinite(asset.maxAnisotropy) && std::isfinite(asset.minLod) &&
            (!asset.maxLod || (std::isfinite(*asset.maxLod) && asset.minLod <= *asset.maxLod)),
        "invalid sampler: {}",
        id
    );
    CHECK(!asset.unnormalizedCoordinates, "slang-rhi requires normalized sampler coordinates: {}", id);

    rhi::SamplerDesc desc;
    desc.minFilter      = filterMode(asset.minFilter == SamplerAsset::Filter::Linear);
    desc.magFilter      = filterMode(asset.magFilter == SamplerAsset::Filter::Linear);
    desc.mipFilter      = filterMode(asset.mipmapMode == SamplerAsset::MipmapMode::Linear);
    desc.addressU       = addressMode(asset.addressModeU);
    desc.addressV       = addressMode(asset.addressModeV);
    desc.addressW       = addressMode(asset.addressModeW);
    desc.mipLODBias     = asset.mipLodBias;
    desc.maxAnisotropy  = asset.anisotropyEnable ? uint32_t(asset.maxAnisotropy) : 1;
    desc.minLOD         = asset.minLod;
    desc.maxLOD         = asset.maxLod.value_or(std::numeric_limits<float>::max());
    desc.reductionOp    = asset.compareEnable ? rhi::TextureReductionOp::Comparison : rhi::TextureReductionOp::Average;
    desc.comparisonFunc = static_cast<rhi::ComparisonFunc>(asset.compareOp);

    const auto border = borderColor(asset.borderColor);
    for (size_t channel = 0; channel < border.size(); ++channel)
        desc.borderColor[channel] = border[channel];

    rhi::ComPtr<rhi::ISampler> created;
    rhiCheck(device->createSampler(desc, created.writeRef()));

    return samplers.emplace(id, std::move(created)).first->second;
}
