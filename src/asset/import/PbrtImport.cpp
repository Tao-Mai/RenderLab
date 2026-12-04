/***************************************************************************
 # Copyright (c) 2015-23, NVIDIA CORPORATION. All rights reserved.
 #
 # Redistribution and use in source and binary forms, with or without
 # modification, are permitted provided that the following conditions
 # are met:
 #  * Redistributions of source code must retain the above copyright
 #    notice, this list of conditions and the following disclaimer.
 #  * Redistributions in binary form must reproduce the above copyright
 #    notice, this list of conditions and the following disclaimer in the
 #    documentation and/or other materials provided with the distribution.
 #  * Neither the name of NVIDIA CORPORATION nor the names of its
 #    contributors may be used to endorse or promote products derived
 #    from this software without specific prior written permission.
 #
 # THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS "AS IS" AND ANY
 # EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 # IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 # PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR
 # CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 # EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 # PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 # PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 # OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 # (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 # OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 **************************************************************************/
// Adapted to RenderLab from Falcor d3739467 PBRTImporter (default StandardMaterial path).
#include "asset/import/PbrtImport.h"
#include "asset/AssetManager.h"

#include "asset/import/AssimpImport.h"
#include "asset/import/ImportId.h"
#include "asset/import/pbrt/Material.h"
#include "asset/import/pbrt/Scene.h"

#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace
{
constexpr float kCameraNearPlane      = 0.1f;
constexpr float kCameraFarPlane       = 1000.0f;
constexpr float kCameraFrameTolerance = 1e-4f;
constexpr uint32_t kSphereSegmentsU = 32;
constexpr uint32_t kSphereSegmentsV = 16;

MeshGeometry readSphere(const pbrt::Parameters& parameters)
{
    parameters.checkSupported({"radius", "zmin", "zmax", "phimax"});
    parameters.warnIgnored({"zmin", "zmax", "phimax"});
    const auto radius = parameters.getFloat("radius", 1.0f);
    CHECK(radius > 0, "{}: invalid sphere radius {}", parameters.location, radius);
    MeshGeometry result;
    for (uint32_t v = 0; v <= kSphereSegmentsV; ++v)
        for (uint32_t u = 0; u <= kSphereSegmentsU; ++u)
        {
            const glm::vec2 uv{float(u) / kSphereSegmentsU, float(v) / kSphereSegmentsV};
            const auto theta = uv.x * glm::two_pi<float>();
            const auto phi = uv.y * glm::pi<float>();
            const glm::vec3 normal = v == 0 ? glm::vec3{0, 1, 0} : v == kSphereSegmentsV ? glm::vec3{0, -1, 0} :
                                    glm::vec3{std::cos(theta) * std::sin(phi), std::cos(phi), std::sin(theta) * std::sin(phi)};
            Vertex vertex;
            vertex.position = normal * radius;
            vertex.normal = normal;
            vertex.texcoord = uv;
            result.vertices.push_back(vertex);
        }
    for (uint32_t v = 0; v < kSphereSegmentsV; ++v)
        for (uint32_t u = 0; u < kSphereSegmentsU; ++u)
        {
            const auto i0 = v * (kSphereSegmentsU + 1) + u;
            const auto i1 = i0 + 1;
            const auto i2 = i0 + kSphereSegmentsU + 1;
            const auto i3 = i2 + 1;
            if (v > 0)
                result.indices.insert(result.indices.end(), {i0, i1, i2});
            if (v + 1 < kSphereSegmentsV)
                result.indices.insert(result.indices.end(), {i2, i1, i3});
        }
    generateTangents(result, 0, static_cast<uint32_t>(result.indices.size()));

    return result;
}

MeshGeometry readTriangleMesh(const pbrt::Parameters& parameters)
{
    parameters.checkSupported({"P", "N", "uv", "indices", "S", "faceIndices"});
    parameters.warnIgnored({"S", "faceIndices"});
    const auto positions = parameters.getFloats("P", "point3");
    const auto normals   = parameters.getFloats("N", "normal");
    const auto texcoords = parameters.getFloats("uv", "point2");
    auto       indices   = parameters.getIndices("indices");
    CHECK(!positions.empty() && positions.size() % 3 == 0, "{}: invalid trianglemesh positions", parameters.location);
    const auto vertexCount = positions.size() / 3;
    CHECK(normals.size() == positions.size(), "{}: trianglemesh requires one normal N per vertex", parameters.location);
    CHECK(
        texcoords.empty() || texcoords.size() == vertexCount * 2,
        "{}: UV count differs from vertex count",
        parameters.location
    );
    if (!parameters.find("indices") && vertexCount == 3)
        indices = {0, 1, 2};
    CHECK(!indices.empty() && indices.size() % 3 == 0, "{}: missing or invalid triangle indices", parameters.location);
    for (auto index : indices)
        CHECK(
            index < vertexCount,
            "{}: triangle index {} exceeds {} vertices",
            parameters.location,
            index,
            vertexCount
        );

    MeshGeometry result;
    result.vertices.resize(vertexCount);
    for (size_t index = 0; index < vertexCount; ++index)
    {
        auto& vertex    = result.vertices[index];
        vertex.position = {positions[index * 3], positions[index * 3 + 1], positions[index * 3 + 2]};
        const glm::vec3 normal{normals[index * 3], normals[index * 3 + 1], normals[index * 3 + 2]};
        CHECK(glm::dot(normal, normal) > 0, "{}: zero vertex normal", parameters.location);
        vertex.normal   = glm::normalize(normal);
        vertex.texcoord = texcoords.empty() ? glm::vec2{0} : glm::vec2{texcoords[index * 2], texcoords[index * 2 + 1]};
    }

    for (size_t index = 0; index < indices.size(); index += 3)
    {
        const auto a      = indices[index];
        const auto b      = indices[index + 1];
        const auto c      = indices[index + 2];
        const auto normal = glm::cross(
            result.vertices[b].position - result.vertices[a].position,
            result.vertices[c].position - result.vertices[a].position
        );
        CHECK(glm::dot(normal, normal) > 0, "{}: zero-area triangle {}", parameters.location, index / 3);
    }
    result.indices = std::move(indices);
    generateTangents(result, 0, static_cast<uint32_t>(result.indices.size()));

    return result;
}

MeshGeometry readShape(const pbrt::Shape& shape, const std::filesystem::path& directory)
{
    const auto&  entity     = shape.entity;
    const auto&  parameters = entity.parameters;
    MeshGeometry geometry;
    if (entity.type == "plymesh")
    {
        parameters.checkSupported({"filename", "displacement", "displacement.edgelength"});
        parameters.warnIgnored({"displacement", "displacement.edgelength"});
        const auto filename = parameters.getString("filename");
        CHECK(!filename.empty(), "{}: plymesh requires filename", parameters.location);
        // Falcor TriangleMesh::createFromFile also uses Assimp with flipped UVs
        // and flat generated normals. Reuse the existing geometry-only stage.
        auto importer = std::make_shared<AssimpImport>(directory / filename);
        geometry      = std::move(importer->prepareMesh().geometry);
    }
    else if (entity.type == "sphere")
        geometry = readSphere(parameters);
    else if (entity.type == "trianglemesh")
        geometry = readTriangleMesh(parameters);
    else
        LOG_FATAL("{}: unsupported PBRT shape '{}'", parameters.location, entity.type);

    // Falcor changes front-face winding, not the supplied vertex normals.
    if (shape.reverseOrientation)
        for (size_t index = 0; index < geometry.indices.size(); index += 3)
            std::swap(geometry.indices[index + 1], geometry.indices[index + 2]);

    return geometry;
}

ModelImport::Camera readCamera(const pbrt::ParsedScene& scene)
{
    const auto& entity     = scene.camera;
    const auto& parameters = entity.parameters;
    CHECK(entity.type == "perspective", "{}: unsupported PBRT camera '{}'", parameters.location, entity.type);
    parameters.checkSupported({"fov", "lensradius", "focaldistance", "frameaspectratio", "screenwindow"});
    parameters.warnIgnored({"frameaspectratio", "screenwindow"});
    const auto& transform = scene.worldFromCamera;
    const auto  forward   = glm::normalize(glm::vec3{transform[2]});
    const auto  right     = glm::cross(forward, glm::vec3{0, 1, 0});
    CHECK(glm::dot(right, right) > 0, "{}: vertical PBRT cameras are not supported", parameters.location);
    const auto up = glm::normalize(glm::cross(right, forward));
    CHECK(
        glm::length(up - glm::normalize(glm::vec3{transform[1]})) < kCameraFrameTolerance,
        "{}: camera roll is not supported by RenderLab",
        parameters.location
    );

    // Falcor builds worldFromCamera * invertZ; camera forward is therefore +Z
    // in the original PBRT camera frame. FOV is treated as vertical degrees.
    ModelImport::Camera camera{
        .position      = glm::vec3{transform[3]},
        .direction     = forward,
        .fieldOfView   = parameters.getFloat("fov", 90.0f),
        .nearPlane     = kCameraNearPlane,
        .farPlane      = kCameraFarPlane,
        .lensRadius    = parameters.getFloat("lensradius", 0.0f),
        .focalDistance = parameters.getFloat("focaldistance", 1e6f),
    };
    CHECK(
        camera.lensRadius >= 0 && camera.focalDistance > 0,
        "{}: invalid camera lens parameters",
        parameters.location
    );
    CHECK(camera.fieldOfView > 0 && camera.fieldOfView < 180, "{}: invalid camera field of view", parameters.location);

    return camera;
}
}  // namespace

PbrtImport::PbrtImport(const std::filesystem::path& path) : ModelImport(path)
{
    const auto scene = pbrt::parseScene(source);
    camera           = readCamera(scene);
    std::map<std::string, TextureBinding, std::less<>> textures;
    for (const auto& [name, entity] : scene.textures)
    {
        const auto& parameters = entity.parameters;
        CHECK(entity.type == "imagemap", "{}: unsupported PBRT texture '{}'", parameters.location, entity.type);
        parameters.checkSupported({"filename", "filter", "mapping", "wrap", "uscale", "vscale", "udelta", "vdelta"});
        CHECK(parameters.getString("mapping", "uv") == "uv", "{}: unsupported texture mapping", parameters.location);
        CHECK(parameters.getFloat("uscale", 1) == 1 && parameters.getFloat("vscale", 1) == 1 &&
              parameters.getFloat("udelta", 0) == 0 && parameters.getFloat("vdelta", 0) == 0,
              "{}: texture coordinate transforms are unsupported", parameters.location);
        CHECK(parameters.getString("wrap", "repeat") == "repeat", "{}: unsupported texture wrapping", parameters.location);
        const auto filter = parameters.getString("filter", "bilinear");
        CHECK(filter == "bilinear" || filter == "trilinear", "{}: unsupported texture filter '{}'", parameters.location, filter);
        const auto filename = parameters.getString("filename");
        CHECK(!filename.empty(), "{}: imagemap requires filename", parameters.location);
        textures.emplace(name, TextureBinding{AssetImporter::importTexture({.source = entity.directory / filename, .colorSpace = ColorSpace::Srgb}),
                                               BuiltinAssets::Sampler::linearRepeat});
    }
    for (const auto& material : scene.materials)
        materials.push_back(pbrt::createMaterial(material, textures));
    materialNames.resize(materials.size());
    for (const auto& [name, index] : scene.namedMaterials)
        materialNames[index] = name;

    std::optional<uint32_t> defaultMaterial;
    for (const auto& shape : scene.shapes)
    {
        std::optional<uint32_t> materialIndex;
        if (const auto* index = std::get_if<uint32_t>(&shape.material))
            materialIndex = *index;
        else if (const auto* name = std::get_if<std::string>(&shape.material))
        {
            const auto found = scene.namedMaterials.find(*name);
            CHECK(
                found != scene.namedMaterials.end(),
                "{}: undefined material '{}'",
                shape.entity.parameters.location,
                *name
            );
            materialIndex = found->second;
        }

        if (shape.areaLight)
        {
            const auto materialName = materialIndex ? materialNames[*materialIndex] : std::string{};
            auto emissive =
                pbrt::createEmissiveMaterial(*shape.areaLight, materialIndex ? &materials[*materialIndex] : nullptr);
            materialIndex = static_cast<uint32_t>(materials.size());
            materials.push_back(std::move(emissive));
            materialNames.push_back(materialName);
        }
        else if (!materialIndex)
        {
            if (!defaultMaterial)
            {
                defaultMaterial = static_cast<uint32_t>(materials.size());
                materials.push_back(pbrt::createDefaultMaterial());
                materialNames.emplace_back();
            }
            materialIndex = defaultMaterial;
        }

        const auto name =
            shape.entity.type == "plymesh" ? shape.entity.parameters.getString("filename") : shape.entity.type;
        meshes.push_back({name, shape.transform, readShape(shape, shape.entity.directory), *materialIndex});
    }
    LOG_INFO("PBRT parsed '{}': {} shapes, {} StandardMaterials", source.string(), meshes.size(), materials.size());
}

void PbrtImport::visitNodes(const std::function<void(const Node&)>& visitor, float importScale) const
{
    const auto root           = glm::scale(glm::mat4{1.0f}, glm::vec3{importScale});
    auto       importedCamera = camera;
    importedCamera.position *= importScale;
    importedCamera.nearPlane *= importScale;
    importedCamera.farPlane *= importScale;
    importedCamera.lensRadius *= importScale;
    importedCamera.focalDistance *= importScale;
    visitor({.index = static_cast<uint32_t>(meshes.size()), .name = "Camera", .world = root, .camera = importedCamera});
    for (uint32_t index = 0; index < meshes.size(); ++index)
    {
        const auto& mesh = meshes[index];
        visitor({.index = index, .name = mesh.name, .world = root * mesh.transform, .meshes = {index}});
    }
}

AssetImporter::PreparedMesh PbrtImport::readMesh(std::optional<uint32_t> meshIndex) const
{
    AssetImporter::PreparedMesh result;
    if (meshIndex)
    {
        CHECK(*meshIndex < meshes.size(), "PBRT mesh index {} out of range in '{}'", *meshIndex, source.string());
        const auto& mesh = meshes[*meshIndex];
        result.geometry  = mesh.geometry;
        result.submeshes.push_back(
            {0, static_cast<uint32_t>(result.geometry.indices.size()), static_cast<int>(mesh.materialIndex)}
        );
    }
    else
    {
        for (const auto& mesh : meshes)
        {
            const auto& geometry    = mesh.geometry;
            const auto  firstVertex = static_cast<uint32_t>(result.geometry.vertices.size());
            const auto  firstIndex  = static_cast<uint32_t>(result.geometry.indices.size());
            result.geometry.vertices
                .insert(result.geometry.vertices.end(), geometry.vertices.begin(), geometry.vertices.end());
            for (auto index : geometry.indices)
                result.geometry.indices.push_back(firstVertex + index);
            asset_import::transformVertices(result.geometry, firstVertex, mesh.transform);
            if (glm::determinant(glm::mat3{mesh.transform}) < 0)
                for (size_t index = firstIndex; index < result.geometry.indices.size(); index += 3)
                    std::swap(result.geometry.indices[index + 1], result.geometry.indices[index + 2]);
            result.submeshes.push_back(
                {firstIndex, static_cast<uint32_t>(geometry.indices.size()), static_cast<int>(mesh.materialIndex)}
            );
        }
    }

    return result;
}

std::vector<StandardMaterial::ID> PbrtImport::importMaterials()
{
    std::vector<StandardMaterial::ID> ids{BuiltinAssets::Material::white};
    for (size_t index = 0; index < materials.size(); ++index)
    {
        auto material = materials[index];
        material.id =
            asset_import::nextId<StandardMaterial>(std::format("{}_material{}", source.stem().string(), index));
        ids.push_back(AssetManager::get().save(std::move(material)));
    }

    return ids;
}
