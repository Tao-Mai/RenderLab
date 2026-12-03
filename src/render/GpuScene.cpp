#include "render/GpuScene.h"

#include "asset/AssetManager.h"
#include "core/Vertex.h"
#include "render/RhiUtils.h"
#include "render/resources/RenderResourceManager.h"
#include "render/resources/ShaderBinder.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

void GpuScene::init(
    rhi::IDevice&          targetDevice,
    const AssetManager&    targetAssets,
    RenderResourceManager& targetResources,
    ShaderManager&         targetShaders
)
{
    device    = &targetDevice;
    assets    = &targetAssets;
    resources = &targetResources;
    shaders   = &targetShaders;

    materialTable.init(*device, *resources);
    analytic.init(*device);
    emissive.init(*device);
}

void GpuScene::clearSceneState()
{
    environmentMapId.reset();
    environment = nullptr;
    draws.clear();
    sceneBounds = {};
    objectModels.clear();
    previousObjects.clear();
    meshAssetRevision = 0;
    materialAssetRevision.reset();
    previousCamera.reset();
    cameraExtent         = {0, 0};
    cameraData           = {};
    lightCount           = 0;
    geometryBuffersDirty = true;
    instanceBuffersDirty = true;
    hasPrevWorldMatrices = false;
    meshSpans.clear();
}

void GpuScene::reset()
{
    generation = 0;
    clearSceneState();
    materialTable.reset();
    analytic.reset();
    emissive.reset();
    acceleration.reset();
}

void GpuScene::shutdown() noexcept
{
    generation = 0;
    clearSceneState();
    vertexBuffer.setNull();
    indexBuffer.setNull();
    worldMatrixBuffer.setNull();
    prevWorldMatrixBuffer.setNull();
    inverseTransposeWorldMatrixBuffer.setNull();
    geometryInstanceBuffer.setNull();
    acceleration.reset();
    emissive.shutdown();
    analytic.shutdown();
    materialTable.shutdown();
    device    = nullptr;
    assets    = nullptr;
    resources = nullptr;
    shaders   = nullptr;
}

SceneUpdateFlags GpuScene::update(
    const Scene& source, uint64_t sceneGeneration, glm::uvec2 extent, rhi::ICommandEncoder& commands
)
{
    auto updates = SceneUpdateFlags::None;
    if (generation != sceneGeneration)
    {
        reset();
        generation = sceneGeneration;
        updates    = SceneUpdateFlags::Scene | SceneUpdateFlags::Geometry | SceneUpdateFlags::Materials;
    }

    updates |= updateObjects(source.objects, commands);

    if (analytic.update(source.analyticLights, *device, commands))
        updates |= SceneUpdateFlags::AnalyticLights;

    if (updateEnvironment(source, commands))
        updates |= SceneUpdateFlags::Environment;

    if (materialTable.upload(commands))
        updates |= SceneUpdateFlags::Materials;

    return updates | updateGlobals(source.camera, extent);
}

SceneUpdateFlags GpuScene::updateObjects(std::span<const Object> objects, rhi::ICommandEncoder& commands)
{
    hasPrevWorldMatrices = false;

    const auto meshRevision     = assets->contentRevision<MeshAsset>();
    const auto materialRevision = std::max({
        assets->contentRevision<StandardMaterial>(),
        assets->contentRevision<TextureAsset>(),
        assets->contentRevision<SamplerAsset>(),
    });

    const bool objectMeshesChanged =
        !std::ranges::equal(objects, previousObjects, {}, &Object::meshId, &Object::meshId);
    const bool objectInstancesChanged = objectMeshesChanged ||
        !std::ranges::equal(objects, previousObjects, {}, &Object::transform, &Object::transform);
    const bool meshLayoutChanged = meshAssetRevision != meshRevision || objectMeshesChanged;
    const bool resolveMaterials  = meshLayoutChanged || materialAssetRevision != materialRevision;

    if (!objectInstancesChanged && !resolveMaterials)
        return SceneUpdateFlags::None;

    if (objectInstancesChanged && !meshLayoutChanged && !objectModels.empty())
    {
        uploadBuffer(*device, commands, prevWorldMatrixBuffer, std::as_bytes(std::span{objectModels}));
        hasPrevWorldMatrices = true;
    }

    const auto previousEmissionRevision = materialTable.emissionRevision();
    const auto previousDrawCount        = draws.size();
    objectModels.clear();
    objectModels.reserve(objects.size());

    size_t              drawIndex = 0;
    std::optional<Aabb> bounds;
    bool                meshSetChanged          = meshLayoutChanged;
    bool                geometryChanged         = false;
    bool                materialBindingsChanged = false;
    bool                opacityChanged          = false;

    for (const auto& object : objects)
    {
        const auto& asset = assets->get(object.meshId);
        if (asset.submeshes.empty())
            continue;

        const auto& mesh        = resources->mesh(object.meshId, commands);
        const auto  model       = object.transform.matrix();
        const auto  worldBounds = asset.bounds.transformed(model);
        if (bounds)
        {
            bounds->min = glm::min(bounds->min, worldBounds.min);
            bounds->max = glm::max(bounds->max, worldBounds.max);
        }
        else
            bounds = worldBounds;

        const uint32_t matrixID = static_cast<uint32_t>(objectModels.size());
        objectModels.push_back(model);

        for (const auto& submesh : asset.submeshes)
        {
            const bool added         = drawIndex >= previousDrawCount;
            auto&      draw          = added ? draws.emplace_back() : draws[drawIndex];
            const auto materialIndex = resolveMaterials ? materialTable.resolve(submesh.materialId, *assets)
                                                        : draw.materialIndex;
            const bool isOpaque      = materialTable.data(materialIndex).alphaMode == kAlphaModeOpaque;

            const bool placementChanged = added || draw.mesh != &mesh || draw.firstIndex != submesh.firstIndex ||
                draw.indexCount != submesh.indexCount || draw.model != model || draw.matrixID != matrixID;
            const bool bindingChanged = added || draw.materialIndex != materialIndex;
            if ((placementChanged || bindingChanged) &&
                ((!added && materialTable.info(draw.materialIndex).emissive) ||
                 materialTable.info(materialIndex).emissive))
                emissive.invalidate();

            meshSetChanged |= added || draw.mesh != &mesh;
            geometryChanged |= placementChanged;
            materialBindingsChanged |= bindingChanged;
            opacityChanged |= added || draw.isOpaque != isOpaque;
            draw = {
                .mesh          = &mesh,
                .asset         = &asset,
                .model         = model,
                .matrixID      = matrixID,
                .firstIndex    = submesh.firstIndex,
                .indexCount    = submesh.indexCount,
                .materialIndex = materialIndex,
                .isOpaque      = isOpaque,
            };
            ++drawIndex;
        }
    }

    sceneBounds = bounds.value_or(Aabb{});

    if (drawIndex < previousDrawCount)
        draws.resize(drawIndex);
    if (drawIndex != previousDrawCount || materialTable.emissionRevision() != previousEmissionRevision)
        emissive.invalidate();

    geometryChanged |= drawIndex != previousDrawCount;
    const bool drawLayoutChanged = meshSetChanged || drawIndex != previousDrawCount;
    geometryBuffersDirty |= drawLayoutChanged;
    hasPrevWorldMatrices &= !drawLayoutChanged;
    instanceBuffersDirty |= geometryChanged || materialBindingsChanged;

    if (geometryChanged || opacityChanged)
        acceleration.invalidate();

    if (objectInstancesChanged)
        previousObjects.assign(objects.begin(), objects.end());
    meshAssetRevision     = meshRevision;
    materialAssetRevision = materialRevision;

    auto updates = SceneUpdateFlags::None;
    if (geometryChanged)
        updates |= SceneUpdateFlags::Geometry;
    if (materialBindingsChanged)
        updates |= SceneUpdateFlags::Materials | SceneUpdateFlags::MaterialBindings;

    return updates;
}

bool GpuScene::updateEnvironment(const Scene& source, rhi::ICommandEncoder& commands)
{
    if (environmentMapId == source.environmentMap)
        return false;

    environmentMapId = source.environmentMap;
    environment      = environmentMapId ? &resources->environmentMap(*environmentMapId, commands) : nullptr;

    return true;
}

SceneUpdateFlags GpuScene::updateGlobals(const Camera& camera, glm::uvec2 extent)
{
    const auto aspect                 = float(extent.x) / float(extent.y);
    const bool resetHistory           = !previousCamera || cameraExtent != extent;
    const bool cameraChanged          = previousCamera != camera || cameraExtent != extent;
    const auto previousViewProjection = cameraData.viewProjMat;
    const auto previousPosition       = cameraData.posW;

    if (cameraChanged)
    {
        const auto  view           = camera.viewMatrix();
        const auto  viewProjection = camera.projectionMatrix(aspect) * view;
        const float halfHeight     = std::tan(glm::radians(camera.fieldOfView) * 0.5f);
        cameraData                 = {
            .viewMat     = view,
            .viewProjMat = viewProjection,
            .posW        = camera.position,
            .nearZ       = camera.nearPlane,
            .cameraU     = camera.right() * (halfHeight * aspect),
            .farZ        = camera.farPlane,
            .cameraV     = camera.up() * halfHeight,
            .cameraW     = camera.forward(),
        };
        previousCamera = camera;
        cameraExtent   = extent;
    }

    // Advance every frame, including the first stationary frame after camera motion.
    cameraData.prevViewProjMat = resetHistory ? cameraData.viewProjMat : previousViewProjection;
    cameraData.prevPosW        = resetHistory ? cameraData.posW : previousPosition;
    lightCount                 = static_cast<uint32_t>(analytic.data().size());

    return cameraChanged ? SceneUpdateFlags::Camera : SceneUpdateFlags::None;
}

rhi::IAccelerationStructure* GpuScene::prepareRayTracing(rhi::ICommandEncoder& commands)
{
    auto* tlas = acceleration.getOrBuild(*device, commands, draws);
    if (geometryBuffersDirty)
    {
        uploadGeometryBuffers(commands);
        geometryBuffersDirty = false;
        instanceBuffersDirty = true;
    }
    if (instanceBuffersDirty)
    {
        uploadInstanceData(commands);
        instanceBuffersDirty = false;
    }

    return tlas;
}

void GpuScene::prepareEmissiveLights(rhi::ICommandEncoder& commands)
{
    if (!emissive.isDirty())
        return;

    auto* tlas = prepareRayTracing(commands);
    emissive.prepare(*device, commands, *shaders, *this, tlas, draws, materialTable);
}

void GpuScene::uploadGeometryBuffers(rhi::ICommandEncoder& commands)
{
    meshSpans.clear();
    std::vector<const GpuMesh*> uniqueMeshes;
    uint32_t                    totalVertices = 0;
    uint32_t                    totalIndices  = 0;

    for (const auto& draw : draws)
    {
        const auto [it, inserted] = meshSpans.try_emplace(draw.mesh);
        if (!inserted)
            continue;

        it->second = {
            .geometryID   = static_cast<uint32_t>(uniqueMeshes.size()),
            .vbOffset     = totalVertices,
            .ibBaseOffset = totalIndices,
        };
        uniqueMeshes.push_back(draw.mesh);
        totalVertices += draw.mesh->vertexCount();
        totalIndices += draw.mesh->indexCount();
    }

    const auto usage = rhi::BufferUsage::ShaderResource | rhi::BufferUsage::CopyDestination;

    rhi::BufferDesc vertexDesc;
    vertexDesc.size  = uint64_t(std::max(totalVertices, 1u)) * sizeof(Vertex);
    vertexDesc.usage = usage;
    rhiCheck(device->createBuffer(vertexDesc, nullptr, vertexBuffer.writeRef()));

    rhi::BufferDesc indexDesc;
    indexDesc.size  = uint64_t(std::max(totalIndices, 1u)) * sizeof(uint32_t);
    indexDesc.usage = usage;
    rhiCheck(device->createBuffer(indexDesc, nullptr, indexBuffer.writeRef()));

    if (uniqueMeshes.empty())
        return;

    for (const GpuMesh* mesh : uniqueMeshes)
    {
        const auto& span = meshSpans.at(mesh);
        if (mesh->vertexCount() > 0)
            commands.copyBuffer(
                vertexBuffer,
                uint64_t(span.vbOffset) * sizeof(Vertex),
                mesh->vertices(),
                0,
                uint64_t(mesh->vertexCount()) * sizeof(Vertex)
            );
        if (mesh->indexCount() > 0)
            commands.copyBuffer(
                indexBuffer,
                uint64_t(span.ibBaseOffset) * sizeof(uint32_t),
                mesh->indices(),
                0,
                uint64_t(mesh->indexCount()) * sizeof(uint32_t)
            );
    }
    commands.globalBarrier();
}

void GpuScene::uploadInstanceData(rhi::ICommandEncoder& commands)
{
    const size_t           matrixCount = std::max<size_t>(objectModels.size(), 1);
    std::vector<glm::mat4> worldMatrices(matrixCount, glm::mat4{1.0f});
    std::vector<glm::mat4> inverseTransposeWorldMatrices(matrixCount, glm::mat4{1.0f});
    for (size_t index = 0; index < objectModels.size(); ++index)
    {
        worldMatrices[index]                 = objectModels[index];
        inverseTransposeWorldMatrices[index] = glm::transpose(glm::inverse(objectModels[index]));
    }

    std::vector<GeometryInstanceData> instances(std::max<size_t>(draws.size(), 1));
    for (uint32_t index = 0; index < draws.size(); ++index)
    {
        const auto& draw    = draws[index];
        const auto& span    = meshSpans.at(draw.mesh);
        const bool  flipped = glm::determinant(glm::mat3(draw.model)) < 0.0f;

        uint32_t flags = static_cast<uint32_t>(GeometryType::TriangleMesh) << GeometryInstanceData::kTypeOffset;
        if (flipped)
            flags |= static_cast<uint32_t>(
                GeometryInstanceFlags::TransformFlipped | GeometryInstanceFlags::IsWorldFrontFaceCW
            );

        instances[index] = {
            .flags          = flags,
            .globalMatrixID = draw.matrixID,
            .materialID     = draw.materialIndex,
            .geometryID     = span.geometryID,
            .vbOffset       = span.vbOffset,
            .ibOffset       = span.ibBaseOffset + draw.firstIndex,
            .instanceIndex  = index,
            .geometryIndex  = 0,
        };
    }

    uploadBuffer(*device, commands, worldMatrixBuffer, std::as_bytes(std::span{worldMatrices}));
    uploadBuffer(
        *device, commands, inverseTransposeWorldMatrixBuffer, std::as_bytes(std::span{inverseTransposeWorldMatrices})
    );
    uploadBuffer(*device, commands, geometryInstanceBuffer, std::as_bytes(std::span{instances}));
}

void GpuScene::bindSceneData(rhi::IShaderObject& object, rhi::IAccelerationStructure* tlas) const
{
    const ShaderBinder root(&object);
    const auto         scene             = root["gScene"];
    const auto&        prevWorldMatrices = hasPrevWorldMatrices ? prevWorldMatrixBuffer : worldMatrixBuffer;

    scene["rtAccel"]                       = tlas;
    scene["worldMatrices"]                 = worldMatrixBuffer.get();
    scene["prevWorldMatrices"]             = prevWorldMatrices.get();
    scene["inverseTransposeWorldMatrices"] = inverseTransposeWorldMatrixBuffer.get();
    scene["geometryInstances"]             = geometryInstanceBuffer.get();
    scene["vertices"]                      = vertexBuffer.get();
    scene["indexData"]                     = indexBuffer.get();
    materialTable.bind(object, scene["materials"]);
    scene["lightCount"]                    = lightCount;
    scene["lights"]                        = analytic.buffer();
    emissive.bind(scene["lightCollection"]);
    scene["camera"]["data"]                = cameraData;

    const auto envMap = scene["envMap"];
    if (envMap.find("envMap").isValid())
    {
        CHECK(environment);
        environment->bind(envMap);
    }
}

GpuScene::BoundingSphere GpuScene::getBoundingSphere() const
{
    return {
        .center = (sceneBounds.min + sceneBounds.max) * 0.5f,
        .radius = glm::length(sceneBounds.max - sceneBounds.min) * 0.5f,
    };
}

ShaderDefines GpuScene::getLightingDefines() const
{
    return {
        {"USE_ANALYTIC_LIGHTS", useAnalyticLights() ? "1" : "0"},
        {"USE_EMISSIVE_LIGHTS", useEmissiveLights() ? "1" : "0"},
        {"HAS_ENV", hasEnvironment() ? "1" : "0"},
    };
}
