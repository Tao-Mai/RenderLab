#pragma once

#include "asset/import/ModelImport.h"

class PbrtImport final : public ModelImport
{
public:
    explicit PbrtImport(const std::filesystem::path& source);
    void visitNodes(const std::function<void(const Node&)>& visitor, float importScale = 1.0f) const override;
    [[nodiscard]] std::string materialName(uint32_t materialIndex) const override
    {
        return materialNames[materialIndex];
    }

private:
    struct Mesh
    {
        std::string  name;
        glm::mat4    transform;
        MeshGeometry geometry;
        uint32_t     materialIndex;
    };

    [[nodiscard]] AssetImporter::PreparedMesh       readMesh(std::optional<uint32_t> meshIndex) const override;
    [[nodiscard]] std::vector<StandardMaterial::ID> importMaterials() override;

    std::vector<Mesh>             meshes;
    std::vector<StandardMaterial> materials;
    std::vector<std::string>      materialNames;
    Camera                        camera;
};
