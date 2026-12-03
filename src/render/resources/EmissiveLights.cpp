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
    rhiCheck(device.createBuffer(
        {.size  = sizeof(uint32_t),
         .usage = rhi::BufferUsage::ShaderResource | rhi::BufferUsage::CopyDestination},
        nullptr,
        instanceOffsets.writeRef()
    ));
    rhiCheck(device.createBuffer(
        {.size  = kEmissiveTriangleStride,
         .usage = rhi::BufferUsage::ShaderResource | rhi::BufferUsage::UnorderedAccess},
        nullptr,
        triangles.writeRef()
    ));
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
    if (!dirty)
        return;

    std::vector<BuildParameters> emissiveMeshes;
    std::vector<uint32_t>        offsets(std::max<size_t>(draws.size(), 1), kInvalidLightIndex);
    triangleCount = 0;
    for (uint32_t index = 0; index < draws.size(); ++index)
    {
        const auto& draw = draws[index];
        if (!materials.info(draw.materialIndex).emissive || draw.indexCount == 0)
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
    rhi::ComPtr<rhi::IBuffer> builtTriangles;
    rhiCheck(device.createBuffer(
        {.size  = uint64_t(triangleCount) * kEmissiveTriangleStride,
         .usage = rhi::BufferUsage::ShaderResource | rhi::BufferUsage::UnorderedAccess},
        nullptr,
        builtTriangles.writeRef()
    ));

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
