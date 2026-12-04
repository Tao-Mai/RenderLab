#include "render/graph/RenderPass.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"

#include <algorithm>
#include <utility>

std::optional<size_t> RenderData::findSlot(std::string_view name) const
{
    const auto found = std::ranges::find(ports, name, &ResourceCache::Ports::value_type::first);
    if (found != ports.end())
        return found->second;

    return std::nullopt;
}

rhi::IResource* RenderData::getResource(std::string_view name) const
{
    const auto slot = findSlot(name);

    return slot ? resources.resource(*slot) : nullptr;
}

rhi::ITexture* RenderData::getTexture(std::string_view name) const
{
    return queryResource<rhi::ITexture>(getResource(name)).get();
}

rhi::IBuffer* RenderData::getBuffer(std::string_view name) const
{
    return queryResource<rhi::IBuffer>(getResource(name)).get();
}

rhi::TextureDesc RenderPass::CompileData::getTextureDesc(std::string_view name) const
{
    const auto port = std::ranges::find(ports, name, &ResourceCache::Ports::value_type::first);

    return std::get<rhi::TextureDesc>(resources.description(port->second));
}

void RenderPass::CompileData::addInternalTexture(std::string name, const rhi::TextureDesc& desc) const
{
    const auto slot = resources.addResource(passName + '.' + name, desc);
    ports.emplace_back(std::move(name), slot);
}

RenderPassReflection RenderPass::reflect(const ResourceCache::DefaultProperties&)
{
    return RenderPassReflection(description.ports);
}

bool RenderPass::consumeOptionsChanged(const RenderData& renderData, bool& optionsChanged) const
{
    if (!optionsChanged)
        return false;

    renderData.addRefreshFlags(RenderPassRefreshFlags::RenderOptionsChanged);
    optionsChanged = false;

    return true;
}

bool RenderPass::prepareSceneOrClear(
    RenderContext& context, const RenderData& renderData, std::initializer_list<const char*> clearOutputs
) const
{
    if (!scene)
    {
        float clearColor[4]{};
        for (const auto* output : clearOutputs)
            context.commands->clearTextureFloat(renderData.getTexture(output), rhi::kEntireTexture, clearColor);

        return false;
    }

    scene->prepareEmissiveLights(*context.commands);

    return true;
}
