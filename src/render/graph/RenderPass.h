#pragma once

#include <slang-rhi.h>
#include <glm/vec2.hpp>

#include "editor/Gui.h"
#include "render/RenderContext.h"
#include "render/graph/RenderPassReflection.h"
#include "render/graph/RenderPassStandardFlags.h"
#include "render/graph/ResourceCache.h"

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

class RenderGraphCompiler;
class RenderGraphExe;
class GpuScene;
enum class SceneUpdateFlags : uint32_t;
class RenderPassOptions;

class RenderData
{
public:
    [[nodiscard]] RenderPassRefreshFlags getRefreshFlags() const { return refreshFlags; }
    void                                 addRefreshFlags(RenderPassRefreshFlags flags) const { refreshFlags |= flags; }
    [[nodiscard]] glm::uvec2             getDefaultTextureDims() const { return defaultTexDims; }

    // Resources are owned by the graph.
    [[nodiscard]] rhi::IResource* getResource(std::string_view name) const;
    [[nodiscard]] rhi::ITexture*  getTexture(std::string_view name) const;
    [[nodiscard]] rhi::IBuffer*   getBuffer(std::string_view name) const;

private:
    friend class RenderGraphExe;
    RenderData(
        const ResourceCache::Ports& ports,
        ResourceCache&              resources,
        RenderPassRefreshFlags&     refreshFlags,
        glm::uvec2                  defaultTexDims
    ) :
        ports(ports), resources(resources), refreshFlags(refreshFlags), defaultTexDims(defaultTexDims)
    {
    }

    const ResourceCache::Ports& ports;
    ResourceCache&              resources;
    RenderPassRefreshFlags&     refreshFlags;
    glm::uvec2                  defaultTexDims;

    [[nodiscard]] std::optional<size_t> findSlot(std::string_view name) const;
};

class RenderPass
{
public:
    struct SettingsBinding
    {
        std::string_view key;
        void (*apply)(RenderPass&, const RenderPassOptions&) = nullptr;
        void (*drawEditor)(const RenderPass&, Gui::Widgets&, RenderPassOptions&) = nullptr;
    };

    struct Description
    {
        std::string_view                             type;
        std::span<const RenderPassReflection::Field> ports{};
        SettingsBinding                              settings{};
    };

    struct CompileData
    {
        const std::string&    passName;
        ResourceCache&        resources;
        ResourceCache::Ports& ports;

        [[nodiscard]] rhi::TextureDesc getTextureDesc(std::string_view name) const;
        void                           addInternalTexture(std::string name, const rhi::TextureDesc& desc) const;
    };

    virtual ~RenderPass() = default;

    [[nodiscard]] std::string_view       getType() const { return description.type; }
    [[nodiscard]] const SettingsBinding& getSettingsBinding() const { return description.settings; }
    [[nodiscard]] const std::string&     getName() const { return name; }

    [[nodiscard]] virtual RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults);
    virtual void                               compile(RenderContext* context, const CompileData& compileData) {}
    virtual void                               execute(RenderContext* context, const RenderData& renderData) = 0;
    virtual void                               setScene(GpuScene* nextScene) { scene = nextScene; }
    virtual void                               onSceneUpdates(RenderContext* context, SceneUpdateFlags updates) {}

protected:
    RenderPass(rhi::ComPtr<rhi::IDevice> device, Description description) :
        device(std::move(device)), description(description)
    {
    }

    void requestRecompile() { passChangedCallback(); }
    bool consumeOptionsChanged(const RenderData& renderData, bool& optionsChanged) const;
    bool prepareSceneOrClear(
        RenderContext& context, const RenderData& renderData, std::initializer_list<const char*> clearOutputs
    ) const;

    rhi::ComPtr<rhi::IDevice> device;
    GpuScene*                 scene = nullptr;
    std::string               name;
    std::function<void()>     passChangedCallback = [] {};

    friend class RenderGraph;

private:
    Description description;
};
