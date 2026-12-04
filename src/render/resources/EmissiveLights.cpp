#include "render/resources/EmissiveLights.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/resources/MaterialTable.h"
#include "render/resources/SceneLightConstants.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace
{
struct BuildParameters
{
    uint32_t materialID;
    uint32_t instanceID;
    uint32_t triangleCount;
    uint32_t triangleOffset;
};
static_assert(sizeof(BuildParameters) == 16);
}  // namespace

void EmissiveLights::init(rhi::IDevice& device)
{
    buildProgram.emplace(
        device,
        ComputeProgram::Desc{
            .source = "Scene/Lights/BuildTriangleList.cs.slang",
            .entry  = "buildTriangleList",
        }
    );
    instanceOffsets = createBuffer(
        device, sizeof(uint32_t), rhi::BufferUsage::ShaderResource | rhi::BufferUsage::CopyDestination
    );
    triangles = createBuffer(
        device, kEmissiveTriangleStride, rhi::BufferUsage::ShaderResource | rhi::BufferUsage::UnorderedAccess
    );
}

void EmissiveLights::reset()
{
    triangleCount = 0;
    dirty         = true;
}

void EmissiveLights::shutdown() noexcept
{
    reset();
    buildProgram.reset();
    instanceOffsets.setNull();
    triangles.setNull();
}

void EmissiveLights::prepare(
    rhi::IDevice&                device,
    rhi::ICommandEncoder&        commands,
    ShaderManager&               shaders,
    GpuScene&                    scene,
    rhi::IAccelerationStructure* tlas,
    std::span<const GpuDraw>     draws,
    const MaterialTable&         materials
)
{
    std::vector<BuildParameters> emissiveMeshes;
    std::vector<uint32_t>        offsets(std::max<size_t>(draws.size(), 1), kInvalidLightIndex);
    triangleCount = 0;
    for (uint32_t index = 0; index < draws.size(); ++index)
    {
        const auto& draw = draws[index];
        if (!materials.info(draw.materialIndex).emissive)
            continue;

        const uint32_t count = draw.indexCount / 3;
        offsets[index]       = triangleCount;
        emissiveMeshes.push_back({
            .materialID     = draw.materialIndex,
            .instanceID     = index,
            .triangleCount  = count,
            .triangleOffset = triangleCount,
        });
        triangleCount += count;
    }

    uploadBuffer(device, commands, instanceOffsets, std::as_bytes(std::span{offsets}));
    dirty = false;
    if (triangleCount == 0)
        return;

    // Allocate a new buffer so binding gScene.lightCollection.triangleData (SRV) never aliases gTriangleData (UAV).
    auto builtTriangles = createBuffer(
        device,
        uint64_t(triangleCount) * kEmissiveTriangleStride,
        rhi::BufferUsage::ShaderResource | rhi::BufferUsage::UnorderedAccess
    );

    RenderContext context{.commands = &commands, .shaderManager = &shaders};
    for (const auto& mesh : emissiveMeshes)
    {
        buildProgram->dispatch(
            context,
            scene,
            tlas,
            {mesh.triangleCount, 1, 1},
            [&](ShaderBinder& var)
            {
                var["gTriangleData"] = builtTriangles.get();
                var["CB"]            = mesh;
            }
        );
    }
    commands.globalBarrier();

    triangles = std::move(builtTriangles);
}

void EmissiveLights::bind(const ShaderBinder::Field& field) const
{
    field["triangleCount"]         = triangleCount;
    field["perMeshInstanceOffset"] = instanceOffsets.get();
    field["triangleData"]          = triangles.get();
}
