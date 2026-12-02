#pragma once

#include "asset/import/ModelImport.h"

#include <string_view>

struct _object;

// Executes Python directly against the scene under construction.
class PysceneImport final : public ModelImport
{
public:
    explicit PysceneImport(const std::filesystem::path& source);
    void visitNodes(const std::function<void(const Node&)>& visitor, float importScale = 1.0f) const override;
    [[nodiscard]] std::string materialName(uint32_t materialIndex) const override
    {
        return materials[materialIndex].name;
    }

private:
    struct Material
    {
        std::string      name;
        StandardMaterial value;
    };

    struct Mesh
    {
        std::shared_ptr<ModelImport> importer;
        std::optional<uint32_t>      meshIndex;
        std::vector<int>             materialIndices;
    };

    static _object*                                 call(_object* self, _object* arguments);
    _object*                                        invoke(_object* arguments);
    _object*                                        materialOperation(std::string_view operation, _object* arguments);
    _object*                                        meshOperation(std::string_view operation, _object* arguments);
    _object*                                        addNode(_object* arguments);
    _object*                                        addLight(_object* arguments);
    void                                            importModel(const std::filesystem::path& path);
    [[nodiscard]] AssetImporter::PreparedMesh       readMesh(std::optional<uint32_t> meshIndex) const override;
    [[nodiscard]] std::vector<StandardMaterial::ID> importMaterials() override;

    std::vector<Material> materials;
    std::vector<Mesh>     meshes;
    std::vector<Node>     nodes;
    std::optional<Camera> camera;
};
