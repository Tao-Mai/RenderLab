#include "render/resources/SceneAccelerationStructures.h"

#include "core/Logger.h"
#include "core/Vertex.h"
#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/resources/GpuMesh.h"

namespace
{
// Match the scene mask in the ray tracing shaders.
constexpr uint32_t kSceneMask          = 0x01;
constexpr uint32_t kInstanceIndexLimit = 1u << 24;

rhi::AccelerationStructureBuildInput triangleGeometry(const GpuDraw& draw)
{
    const auto&                          mesh = *draw.mesh;
    rhi::AccelerationStructureBuildInput input{};
    input.type                        = rhi::AccelerationStructureBuildInputType::Triangles;
    input.triangles                   = {};
    input.triangles.vertexBuffers[0]  = mesh.vertices();
    input.triangles.vertexBufferCount = 1;
    input.triangles.vertexFormat      = rhi::Format::RGB32Float;
    input.triangles.vertexCount       = mesh.vertexCount();
    input.triangles.vertexStride      = sizeof(Vertex);
    input.triangles.indexBuffer       = {mesh.indices(), draw.firstIndex * sizeof(uint32_t)};
    input.triangles.indexFormat       = rhi::IndexFormat::Uint32;
    input.triangles.indexCount        = draw.indexCount;
    input.triangles.flags             = rhi::AccelerationStructureGeometryFlags::Opaque;

    return input;
}

rhi::ComPtr<rhi::IAccelerationStructure> buildAccelerationStructure(
    rhi::IDevice&                               device,
    rhi::ICommandEncoder&                       commands,
    rhi::AccelerationStructureKind              kind,
    const rhi::AccelerationStructureBuildInput& input
)
{
    rhi::AccelerationStructureBuildDesc build;
    build.inputs     = &input;
    build.inputCount = 1;
    build.flags      = rhi::AccelerationStructureBuildFlags::PreferFastTrace;

    rhi::AccelerationStructureSizes sizes;
    rhiCheck(device.getAccelerationStructureSizes(build, &sizes));

    rhi::AccelerationStructureDesc desc;
    desc.kind = kind;
    desc.size = sizes.accelerationStructureSize;

    rhi::ComPtr<rhi::IAccelerationStructure> result;
    rhiCheck(device.createAccelerationStructure(desc, result.writeRef()));

    const auto scratch = createBuffer(device, sizes.scratchSize, rhi::BufferUsage::UnorderedAccess);
    commands.buildAccelerationStructure(build, result, nullptr, scratch, 0, nullptr);

    return result;
}

void setInstanceTransform(rhi::AccelerationStructureInstanceDescGeneric& instance, const glm::mat4& model)
{
    for (uint32_t row = 0; row < 3; ++row)
        for (uint32_t column = 0; column < 4; ++column)
            instance.transform[row][column] = model[column][row];
}

std::vector<rhi::AccelerationStructureInstanceDescGeneric> makeInstances(
    std::span<const GpuDraw>                          draws,
    std::span<const rhi::AccelerationStructureHandle> meshBlasAddresses
)
{
    CHECK(draws.size() < kInstanceIndexLimit, "ray tracing instance count exceeds the custom-index limit");

    std::vector<rhi::AccelerationStructureInstanceDescGeneric> instances(draws.size());
    for (size_t index = 0; index < draws.size(); ++index)
    {
        const auto& draw     = draws[index];
        auto&       instance = instances[index];
        setInstanceTransform(instance, draw.model);
        instance.instanceID   = static_cast<uint32_t>(index);
        instance.instanceMask = kSceneMask;
        instance.flags        = rhi::AccelerationStructureInstanceFlags::TriangleFacingCullDisable |
            (draw.isOpaque ? rhi::AccelerationStructureInstanceFlags::ForceOpaque
                           : rhi::AccelerationStructureInstanceFlags::NoOpaque);
        instance.accelerationStructure = meshBlasAddresses[index];
    }

    return instances;
}
}  // namespace

void SceneAccelerationStructures::reset()
{
    meshBlasCache.clear();
    tlas.setNull();
    builtRevision.reset();
    ++revision;
}

rhi::IAccelerationStructure* SceneAccelerationStructures::getOrBuild(
    rhi::IDevice& device, rhi::ICommandEncoder& commands, std::span<const GpuDraw> draws
)
{
    if (builtRevision == revision)
        return tlas;

    const auto meshBlasAddresses = recordBlasBuilds(device, commands, draws);
    const auto instances         = makeInstances(draws, meshBlasAddresses);

    // A submitted command buffer retains its TLAS. Build a new one without modifying the old one.
    tlas = recordTlasBuild(device, commands, instances);
    commands.globalBarrier();
    builtRevision = revision;

    return tlas;
}

std::vector<rhi::AccelerationStructureHandle> SceneAccelerationStructures::recordBlasBuilds(
    rhi::IDevice& device, rhi::ICommandEncoder& commands, std::span<const GpuDraw> draws
)
{
    std::vector<rhi::AccelerationStructureHandle> addresses;
    addresses.reserve(draws.size());

    bool builtBlas = false;
    for (const auto& draw : draws)
    {
        const auto [entry, created] = meshBlasCache.try_emplace(BlasKey{draw.mesh, draw.firstIndex, draw.indexCount});
        auto& blas                  = entry->second;
        if (created)
        {
            CHECK(
                draw.indexCount % 3 == 0,
                "mesh '{}' has {} indices for ray tracing at index {}",
                draw.asset->id,
                draw.indexCount,
                draw.firstIndex
            );

            blas      = buildAccelerationStructure(
                device, commands, rhi::AccelerationStructureKind::BottomLevel, triangleGeometry(draw)
            );
            builtBlas = true;
        }
        addresses.push_back(blas->getHandle());
    }

    if (builtBlas)
        commands.globalBarrier();

    return addresses;
}

rhi::ComPtr<rhi::IAccelerationStructure> SceneAccelerationStructures::recordTlasBuild(
    rhi::IDevice&                                                  device,
    rhi::ICommandEncoder&                                          commands,
    std::span<const rhi::AccelerationStructureInstanceDescGeneric> instances
)
{
    // RHI requires at least one instance. A zero reference is an inactive instance for an empty scene.
    const rhi::AccelerationStructureInstanceDescGeneric inactive{};
    if (instances.empty())
        instances = {&inactive, 1};

    rhi::BufferDesc instanceDesc;
    instanceDesc.size       = instances.size_bytes();
    instanceDesc.memoryType = rhi::MemoryType::Upload;
    instanceDesc.usage      = rhi::BufferUsage::AccelerationStructureBuildInput;

    rhi::ComPtr<rhi::IBuffer> instanceBuffer;
    rhiCheck(device.createBuffer(instanceDesc, instances.data(), instanceBuffer.writeRef()));

    rhi::AccelerationStructureBuildInput geometry{};
    geometry.type      = rhi::AccelerationStructureBuildInputType::Instances;
    geometry.instances = {
        instanceBuffer, sizeof(rhi::AccelerationStructureInstanceDescGeneric), uint32_t(instances.size())
    };

    return buildAccelerationStructure(device, commands, rhi::AccelerationStructureKind::TopLevel, geometry);
}
