#pragma once

#include "render/graph/RenderPass.h"
#include "render/graph/ResourceCache.h"

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class RenderGraph;
class RenderGraphExe;

class RenderGraphCompiler
{
public:
    [[nodiscard]] static std::unique_ptr<RenderGraphExe>
    compile(const RenderGraph& graph, RenderContext* context, const ResourceCache::DefaultProperties& defaults);

private:
    struct PassData
    {
        uint32_t                             index;
        std::string                          name;
        std::shared_ptr<RenderPass>          pass;
        RenderPassReflection                 reflection;
        std::unordered_set<std::string_view> usedOutputs;
    };

    RenderGraphCompiler(const RenderGraph& graph, const ResourceCache::DefaultProperties& defaults) :
        graph(graph), defaults(defaults)
    {
    }

    void preparePasses();
    void resolveResources(ResourceCache& resources);
    void validateGraph(const ResourceCache& resources) const;
    void registerResources(ResourceCache& resources) const;

    const RenderGraph&                      graph;
    const ResourceCache::DefaultProperties& defaults;
    std::vector<PassData>                   passes;
    std::unordered_map<uint32_t, size_t>    passIndices;
};
