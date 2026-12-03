#pragma once

#include <slang-rhi.h>
#include "render/resources/ComputeProgram.h"
#include "render/resources/ShaderBinder.h"

#include <optional>
#include <span>

struct GpuDraw;
class GpuScene;
class MaterialTable;
class ShaderManager;

class EmissiveLights
{
public:
    void init(rhi::IDevice& device);
    void reset();
    void shutdown() noexcept;
    void invalidate() { dirty = true; }
    [[nodiscard]] bool isDirty() const { return dirty; }

    void prepare(
        rhi::IDevice&                device,
        rhi::ICommandEncoder&        commands,
        ShaderManager&               shaders,
        GpuScene&                    scene,
        rhi::IAccelerationStructure* tlas,
        std::span<const GpuDraw>     draws,
        const MaterialTable&         materials
    );

    [[nodiscard]] uint32_t count() const { return triangleCount; }
    void                   bind(const ShaderBinder::Field& field) const;

private:
    std::optional<ComputeProgram> buildProgram;
    rhi::ComPtr<rhi::IBuffer>     instanceOffsets;
    rhi::ComPtr<rhi::IBuffer>     triangles;
    uint32_t                      triangleCount = 0;
    bool                          dirty         = true;
};
