#include "render/RenderConfig.h"

RenderGraphConfiguration& RendererConfig::get(const std::string& id) { return graphs[id]; }

const RenderGraphConfiguration& RendererConfig::get(const std::string& id) const
{
    static const RenderGraphConfiguration kDefault{};

    const auto found = graphs.find(id);
    if (found == graphs.end())
        return kDefault;

    return found->second;
}
