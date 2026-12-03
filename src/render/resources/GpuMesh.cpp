#include "render/resources/GpuMesh.h"

#include "render/RhiUtils.h"

GpuMesh::GpuMesh(rhi::IDevice& device, rhi::ICommandEncoder& commands, const MeshGeometry& geometry) :
    vertexTotal(static_cast<uint32_t>(geometry.vertices.size())),
    indexTotal(static_cast<uint32_t>(geometry.indices.size()))
{
    const auto sharedUsage = rhi::BufferUsage::CopySource | rhi::BufferUsage::CopyDestination |
        rhi::BufferUsage::AccelerationStructureBuildInput | rhi::BufferUsage::ShaderResource;

    rhi::BufferDesc vertexDesc;
    vertexDesc.size  = sizeof(Vertex) * geometry.vertices.size();
    vertexDesc.usage = rhi::BufferUsage::VertexBuffer | sharedUsage;
    rhiCheck(device.createBuffer(vertexDesc, nullptr, vertexBuffer.writeRef()));
    rhiCheck(commands.uploadBufferData(vertexBuffer, 0, vertexDesc.size, geometry.vertices.data()));

    rhi::BufferDesc indexDesc;
    indexDesc.size  = sizeof(uint32_t) * geometry.indices.size();
    indexDesc.usage = rhi::BufferUsage::IndexBuffer | sharedUsage;
    rhiCheck(device.createBuffer(indexDesc, nullptr, indexBuffer.writeRef()));
    rhiCheck(commands.uploadBufferData(indexBuffer, 0, indexDesc.size, geometry.indices.data()));
}
