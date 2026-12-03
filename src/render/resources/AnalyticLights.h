#pragma once

#include <slang-rhi.h>
#include "render/resources/ShaderData.h"
#include "scene/AnalyticLight.h"

#include <span>
#include <vector>

class AnalyticLights
{
public:
    void init(rhi::IDevice& device);
    void reset();
    void shutdown() noexcept;
    bool update(const std::vector<AnalyticLight>& lights, rhi::IDevice& device, rhi::ICommandEncoder& commands);

    [[nodiscard]] std::span<const LightData> data() const { return lights; }

    // Local lights precede infinite lights in data() and the GPU buffer.
    [[nodiscard]] uint32_t      getLocalLightCount() const { return localLightCount; }
    [[nodiscard]] rhi::IBuffer* buffer() const { return lightBuffer; }

private:
    std::vector<AnalyticLight> source;
    std::vector<LightData>     lights;
    uint32_t                   localLightCount = 0;
    rhi::ComPtr<rhi::IBuffer>  lightBuffer;
};
