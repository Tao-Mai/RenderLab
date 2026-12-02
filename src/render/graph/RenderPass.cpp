#include "render/graph/RenderPass.h"

#include "core/Logger.h"
#include "render/GpuScene.h"
#include "render/graph/RenderPassStandardFlags.h"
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
    return static_cast<rhi::ITexture*>(getResource(name));
}

rhi::IBuffer* RenderData::getBuffer(std::string_view name) const
{
    return static_cast<rhi::IBuffer*>(getResource(name));
}

uint64_t RenderData::getHistoryRevision(std::string_view name) const
{
    return resources.historyRevision(*findSlot(name));
}

void RenderData::invalidateHistory(std::string_view name) const { resources.invalidateHistory(*findSlot(name)); }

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

    renderData.getDictionary()[kRenderPassRefreshFlags] |=
        std::to_underlying(RenderPassRefreshFlags::RenderOptionsChanged);
    optionsChanged = false;

    return true;
}

bool RenderPass::prepareSceneOrClear(
    RenderContext& context, const RenderData& renderData, std::initializer_list<const char*> clearOutputs
) const
{
    if (!mpScene)
    {
        float clearColor[4]{};
        for (const auto* name : clearOutputs)
            context.commands->clearTextureFloat(renderData.getTexture(name), rhi::kEntireTexture, clearColor);

        return false;
    }

    mpScene->prepareEmissiveLights(*context.commands);

    return true;
}
