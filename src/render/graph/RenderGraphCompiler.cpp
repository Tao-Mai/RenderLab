#include "render/graph/RenderGraphCompiler.h"

#include "core/Logger.h"
#include "core/ds/DirectedGraphTraversal.h"
#include "render/RenderContext.h"
#include "render/graph/RenderGraph.h"

#include <unordered_set>

namespace
{
using Visibility = RenderPassReflection::Visibility;

std::string resourceKey(std::string_view passName, std::string_view fieldName)
{
    std::string key;
    key.reserve(passName.size() + 1 + fieldName.size());
    key.append(passName);
    key.push_back('.');
    key.append(fieldName);

    return key;
}
}  // namespace

std::unique_ptr<RenderGraphExe> RenderGraphCompiler::compile(
    const RenderGraph& graph, RenderContext* context, const ResourceCache::DefaultProperties& defaults
)
{
    RenderGraphCompiler compiler(graph, defaults);
    auto                executable = std::make_unique<RenderGraphExe>();

    compiler.preparePasses();
    compiler.resolveResources(executable->resources);

    executable->passes.reserve(compiler.passes.size());
    for (const auto& data : compiler.passes)
    {
        ResourceCache::Ports ports;
        ports.reserve(data.reflection.fields().size());
        for (const auto& field : data.reflection.fields())
            if (const auto slot = executable->resources.findSlot(resourceKey(data.name, field.name)))
                ports.emplace_back(field.name, *slot);

        data.pass->compile(context, {data.name, executable->resources, ports});
        executable->passes.push_back({data.pass, std::move(ports)});
    }

    executable->resources.allocateResources(*graph.device);
    executable->outputs.reserve(graph.outputs.size());
    for (size_t index = 0; index < graph.outputs.size(); ++index)
        executable->outputs.push_back(*executable->resources.findSlot(graph.getOutputName(index)));

    return executable;
}

void RenderGraphCompiler::preparePasses()
{
    CHECK(!graph.outputs.empty(), "render graph '{}' has no marked outputs", graph.getName());

    std::unordered_set<uint32_t> roots;
    for (const auto& output : graph.outputs)
        roots.insert(output.nodeId);
    for (const auto& [index, data] : graph.edgeData)
    {
        if (data.srcField.empty())
        {
            const auto& edge = *graph.graph->getEdge(index);
            roots.insert(edge.getSourceNode());
            roots.insert(edge.getDestNode());
        }
    }

    using Flags = DirectedGraphTraversal::Flags;
    std::unordered_set<uint32_t> participating;
    for (const auto root : roots)
    {
        if (participating.contains(root))
            continue;
        DirectedGraphDfsTraversal traversal(*graph.graph, root, Flags::Reverse | Flags::IgnoreVisited);
        for (auto index = traversal.traverse(); index != DirectedGraph::kInvalidID; index = traversal.traverse())
            participating.insert(index);
    }

    passes.reserve(participating.size());
    passIndices.reserve(participating.size());
    for (const auto index : DirectedGraphTopologicalSort::sort(*graph.graph))
    {
        if (!participating.contains(index))
            continue;

        const auto& data       = graph.nodeData.at(index);
        auto        reflection = data.pass->reflect(defaults);
        reflection.applyGraphTextureProperties({defaults.dims.x, defaults.dims.y, 1}, defaults.format);

        std::unordered_set<std::string_view> usedOutputs;
        const auto&                          node = *graph.graph->getNode(index);
        for (uint32_t outgoing = 0; outgoing < node.getOutgoingEdgeCount(); ++outgoing)
        {
            const auto  edgeId     = node.getOutgoingEdge(outgoing);
            const auto& connection = graph.edgeData.at(edgeId);
            if (!connection.srcField.empty() && participating.contains(graph.graph->getEdge(edgeId)->getDestNode()))
                usedOutputs.insert(connection.srcField);
        }
        for (const auto& output : graph.outputs)
            if (output.nodeId == index)
                usedOutputs.insert(output.field);

        passIndices.emplace(index, passes.size());
        passes.push_back({index, data.name, data.pass, std::move(reflection), std::move(usedOutputs)});
    }
}

void RenderGraphCompiler::resolveResources(ResourceCache& resources)
{
    registerResources(resources);
    validateGraph(resources);

    // Connections have applied all declared requirements. Match inputs in execution order.
    for (const auto& data : passes)
    {
        for (const auto& field : data.reflection.fields())
        {
            if (field.matchInput.empty())
                continue;

            if (const auto target = resources.findSlot(resourceKey(data.name, field.name)))
            {
                const auto source = *resources.findSlot(resourceKey(data.name, field.matchInput));
                resources.matchTexture(*target, source, field.textureMatch, defaults);
            }
        }
    }

    resources.applyTextureDefaults(defaults);
    for (size_t index = 0; index < graph.outputs.size(); ++index)
        resources.markOutput(graph.getOutputName(index));
}

void RenderGraphCompiler::validateGraph(const ResourceCache& resources) const
{
    for (const auto& data : passes)
    {
        for (const auto& field : data.reflection.fields())
            if (is_set(field.visibility, Visibility::Input) && !field.optional)
                CHECK(
                    resources.findSlot(resourceKey(data.name, field.name)),
                    "missing graph input '{}.{}'",
                    data.name,
                    field.name
                );
    }

    for (const auto& output : graph.outputs)
    {
        const auto& data  = passes[passIndices.at(output.nodeId)];
        const auto* field = data.reflection.getField(output.field);
        CHECK(field && is_set(field->visibility, Visibility::Output), "unknown output '{}.{}'", data.name, output.field);
    }
}

void RenderGraphCompiler::registerResources(ResourceCache& resources) const
{
    for (const auto& data : passes)
    {
        const auto&                          node = *graph.graph->getNode(data.index);
        std::unordered_set<std::string_view> connected;
        for (uint32_t incoming = 0; incoming < node.getIncomingEdgeCount(); ++incoming)
        {
            const auto  edgeId     = node.getIncomingEdge(incoming);
            const auto& connection = graph.edgeData.at(edgeId);
            if (connection.dstField.empty())
                continue;

            const auto* input      = data.reflection.getField(connection.dstField);
            const auto  producerId = graph.graph->getEdge(edgeId)->getSourceNode();
            const auto& producer   = passes[passIndices.at(producerId)];
            const auto* output     = producer.reflection.getField(connection.srcField);
            const auto  source     = resourceKey(producer.name, connection.srcField);
            const auto  target     = resourceKey(data.name, connection.dstField);
            CHECK(output && is_set(output->visibility, Visibility::Output), "unknown output '{}'", source);
            CHECK(input && is_set(input->visibility, Visibility::Input), "unknown input '{}'", target);

            if (resources.findSlot(source))
                resources.connect(target, source, input->resource);
            connected.insert(connection.dstField);
        }

        for (const auto& field : data.reflection.fields())
        {
            if (connected.contains(field.name) || is_set(field.visibility, Visibility::Input))
                continue;

            if (!field.optional || data.usedOutputs.contains(field.name))
                resources.addResource(resourceKey(data.name, field.name), field.resource);
        }
    }
}
