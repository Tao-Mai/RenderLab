#include "render/resources/GpuMesh.h"

#include "render/RhiUtils.h"

#include <span>

GpuMesh::GpuMesh(rhi::IDevice& device, rhi::ICommandEncoder& commands, const MeshGeometry& geometry) :
    vertexTotal(static_cast<uint32_t>(geometry.vertices.size())),
    indexTotal(static_cast<uint32_t>(geometry.indices.size()))
{
    const auto sharedUsage = rhi::BufferUsage::CopySource | rhi::BufferUsage::CopyDestination |
        rhi::BufferUsage::AccelerationStructureBuildInput | rhi::BufferUsage::ShaderResource;

    uploadBuffer(
        device, commands, vertexBuffer, std::as_bytes(std::span{geometry.vertices}), rhi::BufferUsage::VertexBuffer | sharedUsage
    );
    uploadBuffer(
        device, commands, indexBuffer, std::as_bytes(std::span{geometry.indices}), rhi::BufferUsage::IndexBuffer | sharedUsage
    );
}
