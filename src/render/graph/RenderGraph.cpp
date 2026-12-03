#include "render/graph/RenderGraph.h"

#include "core/Logger.h"
#include "core/ds/DirectedGraphTraversal.h"
#include "render/GpuScene.h"
#include "render/RenderContext.h"
#include "render/RhiUtils.h"

#include <algorithm>
#include <tuple>
#include <utility>

namespace
{
std::pair<std::string_view, std::string_view> parseFieldName(std::string_view name)
{
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos)
        return {name, {}};

    CHECK(dot != 0 && dot + 1 < name.size(), "invalid resource endpoint '{}'", name);

    return {name.substr(0, dot), name.substr(dot + 1)};
}
}  // namespace

RenderGraph::RenderGraph(rhi::ComPtr<rhi::IDevice> device, std::string name) :
    device(std::move(device)), name(std::move(name)), graph(std::make_unique<DirectedGraph>())
{
}

RenderGraph::~RenderGraph()
{
    for (const auto& [index, node] : nodeData)
    {
        node.pass->passChangedCallback = [] {};
        node.pass->setScene(nullptr);
    }
}

uint32_t RenderGraph::getPassIndex(std::string_view passName) const
{
    const auto found = nameToIndex.find(passName);

    return found == nameToIndex.end() ? kInvalidIndex : found->second;
}

uint32_t RenderGraph::addPass(const std::shared_ptr<RenderPass>& pass, std::string passName)
{
    CHECK(pass);
    CHECK(!passName.empty(), "invalid render pass instance name '{}'", passName);
    CHECK(!doesPassExist(passName), "duplicate render pass '{}'", passName);

    const auto index = graph->addNode();
    nameToIndex.emplace(passName, index);
    nodeData.emplace(index, NodeData{passName, pass});
    pass->name                = std::move(passName);
    pass->passChangedCallback = [this] { recompile = true; };
    pass->setScene(scene);
    recompile = true;

    return index;
}

const std::shared_ptr<RenderPass>& RenderGraph::getPass(std::string_view passName) const
{
    const auto index = getPassIndex(passName);
    CHECK(index != kInvalidIndex, "unknown render pass '{}'", passName);

    return nodeData.at(index).pass;
}

void RenderGraph::applyPassSettings(const RenderPassOptions& options)
{
    for (const auto& [index, node] : nodeData)
        if (const auto apply = node.pass->getSettingsBinding().apply)
            apply(*node.pass, options);
}

uint32_t RenderGraph::getEdge(std::string_view source, std::string_view target) const
{
    const auto [srcPass, srcField] = parseFieldName(source);
    const auto [dstPass, dstField] = parseFieldName(target);
    const auto sourceId            = getPassIndex(srcPass);
    const auto targetId            = getPassIndex(dstPass);
    if (sourceId == kInvalidIndex || targetId == kInvalidIndex)
        return kInvalidIndex;

    const auto& node = *graph->getNode(sourceId);
    for (uint32_t index = 0; index < node.getOutgoingEdgeCount(); ++index)
    {
        const auto  edgeId = node.getOutgoingEdge(index);
        const auto& data   = edgeData.at(edgeId);
        if (graph->getEdge(edgeId)->getDestNode() == targetId && data.srcField == srcField && data.dstField == dstField)
            return edgeId;
    }

    return kInvalidIndex;
}

uint32_t RenderGraph::addEdge(std::string_view source, std::string_view target)
{
    const auto [srcPass, srcField] = parseFieldName(source);
    const auto [dstPass, dstField] = parseFieldName(target);
    const auto sourceId            = getPassIndex(srcPass);
    const auto targetId            = getPassIndex(dstPass);
    CHECK(sourceId != kInvalidIndex, "unknown render pass '{}'", srcPass);
    CHECK(targetId != kInvalidIndex, "unknown render pass '{}'", dstPass);
    CHECK(sourceId != targetId && (srcField.empty() == dstField.empty()), "invalid edge '{}' -> '{}'", source, target);

    if (const auto existing = getEdge(source, target); existing != kInvalidIndex)
        return existing;

    if (!dstField.empty())
    {
        const auto& node = *graph->getNode(targetId);
        for (uint32_t index = 0; index < node.getIncomingEdgeCount(); ++index)
            CHECK(
                edgeData.at(node.getIncomingEdge(index)).dstField != dstField,
                "input '{}' already has an edge",
                target
            );
    }

    CHECK(
        !DirectedGraphPathDetector::hasPath(*graph, targetId, sourceId),
        "edge '{}' -> '{}' introduces a cycle",
        source,
        target
    );

    const auto edgeId = graph->addEdge(sourceId, targetId);
    edgeData.emplace(edgeId, EdgeData{std::string{srcField}, std::string{dstField}});
    recompile = true;

    return edgeId;
}

void RenderGraph::markOutput(std::string_view outputName)
{
    const auto [pass, field] = parseFieldName(outputName);
    const auto node          = getPassIndex(pass);
    CHECK(node != kInvalidIndex && !field.empty(), "invalid render graph output '{}'", outputName);

    GraphOut output{node, std::string{field}};
    if (std::ranges::find(outputs, output) == outputs.end())
    {
        outputs.push_back(std::move(output));
        recompile = true;
    }
}

bool RenderGraph::isGraphOutput(std::string_view outputName) const
{
    const auto [pass, field] = parseFieldName(outputName);

    return isGraphOutput(GraphOut{getPassIndex(pass), std::string{field}});
}

bool RenderGraph::isGraphOutput(const GraphOut& output) const
{
    return std::ranges::find(outputs, output) != outputs.end();
}

rhi::ComPtr<rhi::IResource> RenderGraph::getOutput(std::string_view outputName)
{
    CHECK(exe && !recompile, "compile the graph before fetching '{}'", outputName);
    CHECK(isGraphOutput(outputName), "'{}' is not a marked graph output", outputName);

    return exe->getResource(outputName);
}

rhi::ComPtr<rhi::IResource> RenderGraph::getOutput(uint32_t index)
{
    CHECK(exe && !recompile && index < outputs.size());

    return exe->getOutput(index);
}

std::string RenderGraph::getOutputName(size_t index) const
{
    const auto& output = outputs[index];

    return nodeData.at(output.nodeId).name + '.' + output.field;
}

bool RenderGraph::hasSameTopology(const RenderGraph& other) const
{
    if (nodeData.size() != other.nodeData.size() || edgeData.size() != other.edgeData.size() ||
        outputs.size() != other.outputs.size())
        return false;

    for (const auto& [passName, index] : nameToIndex)
    {
        const auto otherIndex = other.getPassIndex(passName);
        if (otherIndex == kInvalidIndex ||
            nodeData.at(index).pass->getType() != other.nodeData.at(otherIndex).pass->getType())
            return false;
    }

    for (size_t index = 0; index < outputs.size(); ++index)
    {
        const auto& output     = outputs[index];
        const auto& nextOutput = other.outputs[index];
        if (output.field != nextOutput.field ||
            nodeData.at(output.nodeId).name != other.nodeData.at(nextOutput.nodeId).name)
            return false;
    }

    const auto edgeEndpoints = [](const RenderGraph& targetGraph)
    {
        std::vector<std::tuple<std::string_view, std::string_view, std::string_view, std::string_view>> endpoints;
        endpoints.reserve(targetGraph.edgeData.size());
        for (const auto& [id, data] : targetGraph.edgeData)
        {
            const auto& edge = *targetGraph.graph->getEdge(id);
            endpoints.emplace_back(
                targetGraph.nodeData.at(edge.getSourceNode()).name,
                data.srcField,
                targetGraph.nodeData.at(edge.getDestNode()).name,
                data.dstField
            );
        }
        std::ranges::sort(endpoints);

        return endpoints;
    };

    return edgeEndpoints(*this) == edgeEndpoints(other);
}

void RenderGraph::onResize(glm::uvec2 extent, rhi::Format format)
{
    const ResourceCache::DefaultProperties defaults{extent, format};
    if (defaults != defaultResourceProps)
    {
        defaultResourceProps = defaults;
        recompile            = true;
    }
}

void RenderGraph::compile(RenderContext* context)
{
    if (!needsCompilation())
        return;

    exe.reset();
    exe       = RenderGraphCompiler::compile(*this, context, defaultResourceProps);
    recompile = false;
}

void RenderGraph::execute(RenderContext* context)
{
    compile(context);
    exe->execute(context, passesDictionary, defaultResourceProps.dims);
}

void RenderGraph::setScene(GpuScene* nextScene)
{
    if (scene == nextScene)
        return;

    scene = nextScene;
    for (const auto& [index, node] : nodeData)
        node.pass->setScene(scene);
}

void RenderGraph::onSceneUpdates(RenderContext* context, SceneUpdateFlags updates)
{
    if (updates == SceneUpdateFlags::None)
        return;

    // The renderer reuses its GpuScene across scene replacements.
    if (is_set(updates, SceneUpdateFlags::Scene))
        for (const auto& [index, node] : nodeData)
            node.pass->setScene(scene);

    for (const auto& [index, node] : nodeData)
        node.pass->onSceneUpdates(context, updates);
}

void RenderGraph::renderUI(const PassEditorContext& context, Gui::Widgets& widgets, RenderPassOptions& options)
{
    if (exe)
        exe->renderUI(context, widgets, options);
}

rhi::ComPtr<rhi::ITexture> RenderGraph::getOutputTexture(std::string_view outputName)
{
    return queryResource<rhi::ITexture>(getOutput(outputName));
}

rhi::ComPtr<rhi::ITexture> RenderGraph::getOutputTexture(uint32_t index)
{
    return queryResource<rhi::ITexture>(getOutput(index));
}
