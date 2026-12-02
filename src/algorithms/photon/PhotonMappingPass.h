#pragma once

#include "render/graph/RenderPass.h"
#include "algorithms/photon/PhotonMappingSettings.h"
#include "render/resources/RayTracingProgram.h"

#include <optional>

class PhotonMappingPass final : public RenderPass
{
public:
    static constexpr std::string_view kType = "Photon Mapping";

    explicit PhotonMappingPass(rhi::ComPtr<rhi::IDevice> device);
    RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults) override;
    void                 compile(RenderContext* context, const CompileData& compileData) override;
    void                 setScene(GpuScene* scene) override;
    void                 onSceneUpdates(RenderContext* context, SceneUpdateFlags updates) override;
    void                 execute(RenderContext* context, const RenderData& renderData) override;

private:
    static bool drawSettings(
        Gui::Widgets&            widgets,
        PhotonMappingSettings&   editedSettings,
        const PhotonMappingPass& pass,
        const PassEditorContext& context
    );
    void onSettingsChanged(const PhotonMappingSettings& previous);

    PhotonMappingSettings            settings;
    std::optional<RayTracingProgram> emission;
    std::optional<RayTracingProgram> gather;
    uint32_t                         sampleIndex    = 0;
    bool                             optionsChanged = false;
};
