#pragma once

#include "core/utils/NonCopyable.h"
#include "asset/AssetID.h"
#include "render/RenderConfig.h"

#include <filesystem>
#include <map>
#include <string>

struct Scene;
struct SceneLayer;

struct SceneConfig
{
    AssetID<Scene>                             initialScene;
    std::map<std::string, AssetID<SceneLayer>> layerSelections;
};

struct EditorConfig
{
    int                         width            = 0;
    int                         height           = 0;
    std::string                 title;
    bool                        showSceneObjects = false;
    std::map<std::string, bool> uiExpanded;
};

struct Config
{
    std::filesystem::path assets;
    SceneConfig           scene;
    EditorConfig          editor;
    RendererConfig        renderer;
};

class ConfigManager final : private NonCopyable
{
public:
    [[nodiscard]] static ConfigManager& get()
    {
        static ConfigManager instance;
        return instance;
    }

    void init();
    void shutdown(bool saveChanges = true);
    [[nodiscard]] std::filesystem::path assetRoot() const;
    [[nodiscard]] std::filesystem::path projectRoot() const;
    [[nodiscard]] std::filesystem::path resolveProjectPath(const std::filesystem::path& path) const;

    Config settings;

private:
    ConfigManager() = default;
    ~ConfigManager() = default;
};
