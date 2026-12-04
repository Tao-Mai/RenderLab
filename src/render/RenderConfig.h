#pragma once

#include "render/graph/GraphParameters.h"
#include "render/graph/RenderPassOptions.h"

#include <map>
#include <string>

struct RenderGraphConfiguration
{
    GraphParameters   parameters;
    RenderPassOptions passes;

    bool operator==(const RenderGraphConfiguration&) const = default;
};

struct RendererConfig
{
    std::string                                     graph = "Minimal";
    std::map<std::string, RenderGraphConfiguration> graphs;

    [[nodiscard]] RenderGraphConfiguration&       get(const std::string& id);
    [[nodiscard]] const RenderGraphConfiguration& get(const std::string& id) const;
    [[nodiscard]] RenderGraphConfiguration&       current() { return get(graph); }
    [[nodiscard]] const RenderGraphConfiguration& current() const { return get(graph); }
};
