#pragma once

#include <slang-rhi.h>
#include <glm/vec2.hpp>

#include "core/ds/DirectedGraph.h"
#include "render/graph/RenderGraphCompiler.h"
#include "render/graph/RenderGraphExe.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class RenderGraph
{
public:
    static constexpr uint32_t kInvalidIndex = DirectedGraph::kInvalidID;

    RenderGraph(rhi::ComPtr<rhi::IDevice> device, std::string name);
    ~RenderGraph();

    uint32_t addPass(const std::shared_ptr<RenderPass>& pass, std::string name);
    uint32_t addEdge(std::string_view source, std::string_view target);
    void     markOutput(std::string_view name);
    void     applyPassSettings(const RenderPassOptions& options);

    [[nodiscard]] const std::shared_ptr<RenderPass>& getPass(std::string_view name) const;
    [[nodiscard]] uint32_t                           getPassIndex(std::string_view name) const;
    [[nodiscard]] bool                               doesPassExist(std::string_view name) const
    {
        return nameToIndex.contains(name);
    }

    [[nodiscard]] bool                        isGraphOutput(std::string_view name) const;
    [[nodiscard]] rhi::ComPtr<rhi::IResource> getOutput(std::string_view name);
    [[nodiscard]] rhi::ComPtr<rhi::IResource> getOutput(uint32_t index);
    [[nodiscard]] rhi::ComPtr<rhi::ITexture>  getOutputTexture(std::string_view name);
    [[nodiscard]] rhi::ComPtr<rhi::ITexture>  getOutputTexture(uint32_t index);
    [[nodiscard]] size_t                      getOutputCount() const { return outputs.size(); }
    [[nodiscard]] std::string                 getOutputName(size_t index) const;
    [[nodiscard]] bool                        hasSameTopology(const RenderGraph& other) const;

    [[nodiscard]] const std::string&      getName() const { return name; }
    [[nodiscard]] uint32_t                getMaxFramesInFlight() const { return exe->getMaxFramesInFlight(); }
    [[nodiscard]] RenderData::Dictionary& getPassesDictionary() { return passesDictionary; }
    [[nodiscard]] bool                    needsCompilation() const { return !exe || recompile; }

    void onResize(glm::uvec2 extent, rhi::Format format);
    void setScene(GpuScene* nextScene);
    void onSceneUpdates(RenderContext* context, SceneUpdateFlags updates);
    void compile(RenderContext* context);
    void execute(RenderContext* context);
    void renderUI(const PassEditorContext& context, Gui::Widgets& widgets, RenderPassOptions& options);

private:
    friend class RenderGraphCompiler;

    struct EdgeData
    {
        std::string srcField;
        std::string dstField;
    };

    struct NodeData
    {
        std::string                 name;
        std::shared_ptr<RenderPass> pass;
    };

    struct GraphOut
    {
        uint32_t    nodeId = kInvalidIndex;
        std::string field;

        bool operator==(const GraphOut&) const = default;
    };

    [[nodiscard]] uint32_t getEdge(std::string_view source, std::string_view target) const;
    [[nodiscard]] bool     isGraphOutput(const GraphOut& output) const;

    rhi::ComPtr<rhi::IDevice>                  device;
    std::string                                name;
    std::unique_ptr<DirectedGraph>             graph;
    std::map<std::string, uint32_t, std::less<>> nameToIndex;
    std::unordered_map<uint32_t, EdgeData>     edgeData;
    std::unordered_map<uint32_t, NodeData>     nodeData;
    std::vector<GraphOut>                      outputs;
    RenderData::Dictionary                     passesDictionary;
    std::unique_ptr<RenderGraphExe>            exe;
    ResourceCache::DefaultProperties           defaultResourceProps;
    GpuScene*                                  scene     = nullptr;
    bool                                       recompile = false;
};
