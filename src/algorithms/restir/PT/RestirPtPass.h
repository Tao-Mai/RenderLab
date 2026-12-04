#pragma once

#include "core/Logger.h"
#include "render/graph/RenderPass.h"
#include "render/resources/RayTracingProgram.h"

struct RestirPtSettings
{
    static constexpr uint32_t kMaxBounces = 12;

    uint32_t maxBounces    = 3;
    float    minRoughness  = 0.2f;
    float    minDistance   = 0.01f;  // World-space minimum reconnection edge length.
    bool     temporalReuse = true;
    bool     spatialReuse  = true;
    bool     indirectOnly  = false;

    bool operator==(const RestirPtSettings&) const = default;

    void validate() const
    {
        CHECK(maxBounces <= kMaxBounces);
        CHECK(minRoughness >= 0.f && minRoughness <= 1.f);
        CHECK(minDistance >= 0.f);
    }
};

class RestirPtPass final : public RenderPass
{
public:
    explicit RestirPtPass(rhi::ComPtr<rhi::IDevice> device);
    RenderPassReflection reflect(const ResourceCache::DefaultProperties& defaults) override;
    void                 compile(RenderContext*, const CompileData& data) override;
    void                 setScene(GpuScene* nextScene) override;
    void                 onSceneUpdates(RenderContext*, SceneUpdateFlags updates) override;
    void                 execute(RenderContext* context, const RenderData& data) override;

private:
    static bool drawSettings(Gui::Widgets&, RestirPtSettings&, const RestirPtPass&);

    RayTracingProgram localProgram;
    RayTracingProgram temporalProgram;
    RayTracingProgram spatialProgram;
    RestirPtSettings  settings;
    uint32_t          sampleIndex    = 0;
    bool              optionsChanged = false;
};
