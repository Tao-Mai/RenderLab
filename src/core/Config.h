#pragma once

#include "asset/AssetID.h"
#include "render/graph/RenderPassOptions.h"

#include <filesystem>
#include <map>
#include <string>
#include <utility>

struct Scene;
struct SceneLayer;

enum class RenderGraphType
{
    Minimal,
    Restir,
    Bdpt,
    PhotonMapping,
    PathReuse,
    GdMlt,
    ImageSpaceControlVariates,
};

enum class PostProcessPipeline
{
    RenderLab,
    Falcor,
};

struct RenderGraphSettings
{
    bool accumulate = true;

    bool hdr = true;

    PostProcessPipeline postProcess = PostProcessPipeline::RenderLab;

    bool bloom = true;

    bool operator==(const RenderGraphSettings&) const = default;
};

struct RenderGraphConfiguration
{
    RenderGraphSettings parameters;
    RenderPassOptions passes;

    bool operator==(const RenderGraphConfiguration&) const = default;
};

struct RenderGraphConfigurations
{
    RenderGraphConfiguration minimal;
    RenderGraphConfiguration restir;
    RenderGraphConfiguration bdpt;
    RenderGraphConfiguration photonMapping;
    RenderGraphConfiguration pathReuse;
    RenderGraphConfiguration gdMlt;
    RenderGraphConfiguration imageSpaceControlVariates;

    [[nodiscard]] RenderGraphConfiguration& get(RenderGraphType type)
    {
        switch (type)
        {
        case RenderGraphType::Minimal: return minimal;
        case RenderGraphType::Restir: return restir;
        case RenderGraphType::Bdpt: return bdpt;
        case RenderGraphType::PhotonMapping: return photonMapping;
        case RenderGraphType::PathReuse: return pathReuse;
        case RenderGraphType::GdMlt: return gdMlt;
        case RenderGraphType::ImageSpaceControlVariates: return imageSpaceControlVariates;
        }

        std::unreachable();
    }

    [[nodiscard]] const RenderGraphConfiguration& get(RenderGraphType type) const
    {
        switch (type)
        {
        case RenderGraphType::Minimal: return minimal;
        case RenderGraphType::Restir: return restir;
        case RenderGraphType::Bdpt: return bdpt;
        case RenderGraphType::PhotonMapping: return photonMapping;
        case RenderGraphType::PathReuse: return pathReuse;
        case RenderGraphType::GdMlt: return gdMlt;
        case RenderGraphType::ImageSpaceControlVariates: return imageSpaceControlVariates;
        }

        std::unreachable();
    }

    bool operator==(const RenderGraphConfigurations&) const = default;
};

inline const RenderGraphConfigurations kDefaultRenderGraphConfigurations{
    .minimal = {},
    .restir = {},
    .bdpt = {},
    .photonMapping = {},
    .pathReuse = {},
    .gdMlt = {},
    .imageSpaceControlVariates = {},
};

struct Config
{
    struct Editor
    {
        int width = 0;

        int height = 0;

        std::string title;

        bool showSceneObjects = false;

        std::map<std::string, AssetID<SceneLayer>> sceneLayerSelections;

        std::map<std::string, bool> uiExpanded;
    };

    struct Renderer
    {
        RenderGraphType graph;

        RenderGraphConfigurations graphs = kDefaultRenderGraphConfigurations;
    };

    std::filesystem::path assets;

    AssetID<Scene> initialScene;

    Editor editor;

    Renderer renderer;
};
