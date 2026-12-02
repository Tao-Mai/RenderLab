#pragma once

#include "algorithms/control_variates/ImageSpaceControlVariatesSettings.h"
#include "render/graph/RenderPass.h"
#include "render/resources/ComputeProgram.h"
#include "render/resources/MaterialTable.h"

#include <optional>

class ImageSpaceControlVariatesPass final : public RenderPass
{
public:
    static constexpr std::string_view kType = "ImageSpaceControlVariates";

    explicit ImageSpaceControlVariatesPass(rhi::ComPtr<rhi::IDevice> device, bool accumulate = true);
    RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults) override;
    void                 compile(RenderContext* context, const CompileData& compileData) override;
    void                 setScene(GpuScene* scene) override;
    void                 onSceneUpdates(RenderContext* context, SceneUpdateFlags updates) override;
    void                 execute(RenderContext* context, const RenderData& renderData) override;

private:
    static bool drawSettings(
        Gui::Widgets&                        widgets,
        ImageSpaceControlVariatesSettings&   editedSettings,
        const ImageSpaceControlVariatesPass& pass,
        const PassEditorContext&             context
    );
    void onSettingsChanged(const ImageSpaceControlVariatesSettings& previous);
    void resetHistory();
    void sample(RenderContext* context, const RenderData& data, uint32_t mode, uint32_t count);
    void reconstruct(RenderContext* context, const RenderData& data, bool controlOnly);

    ImageSpaceControlVariatesSettings settings;
    ComputeProgram                    sampleProgram;
    ComputeProgram                    initializeProgram;
    ComputeProgram                    iterateProgram;
    ComputeProgram                    poissonProgram;
    ComputeProgram                    resolveProgram;
    ComputeProgram                    rerenderProgram;
    std::optional<MaterialTable>      controlMaterials;
    uint32_t                          sampleCount        = 0;
    uint32_t                          controlSampleCount = 0;
    uint32_t                          frameIndex         = 0;
    bool                              accumulate;
    bool                              editedMaterials = false;
    bool                              optionsChanged  = false;
};
