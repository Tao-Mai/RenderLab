#include "core/Config.h"

#include "algorithms/AlgorithmRegistry.h"
#include "core/Json.h"
#include "core/Logger.h"

namespace
{
const std::filesystem::path kConfigFile{RENDERLAB_CONFIG_FILE};
}  // namespace

void ConfigManager::init()
{
    settings = asset_json::load<Config>(kConfigFile);

    CHECK(!settings.assets.empty(), "config '{}' requires an asset directory", kConfigFile.string());
    CHECK(!settings.scene.initialScene.empty(), "config '{}' requires an initial scene", kConfigFile.string());
    CHECK(settings.editor.width > 0 && settings.editor.height > 0);
    CHECK(findAlgorithmGraph(settings.renderer.graph), "config '{}' selects unknown render graph '{}'", kConfigFile.string(), settings.renderer.graph);
    for (const auto& [graphName, _] : settings.renderer.graphs)
    {
        CHECK(
            findAlgorithmGraph(graphName),
            "config '{}' contains unknown render graph '{}'",
            kConfigFile.string(),
            graphName
        );
    }
}

void ConfigManager::shutdown(bool saveChanges)
{
    if (saveChanges)
        asset_json::save(kConfigFile, settings);

    settings = {};
}

std::filesystem::path ConfigManager::assetRoot() const { return (kConfigFile.parent_path() / settings.assets).lexically_normal(); }

std::filesystem::path ConfigManager::projectRoot() const { return kConfigFile.parent_path().parent_path().lexically_normal(); }

std::filesystem::path ConfigManager::resolveProjectPath(const std::filesystem::path& path) const
{
    if (path.is_absolute())
        return path.lexically_normal();

    return (projectRoot() / path).lexically_normal();
}
