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
    PSSMLT,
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
    RenderGraphConfiguration pssMlt;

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
        case RenderGraphType::PSSMLT: return pssMlt;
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
        case RenderGraphType::PSSMLT: return pssMlt;
        }

        std::unreachable();
    }

    bool operator==(const RenderGraphConfigurations&) const = default;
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

        RenderGraphConfigurations graphs;
    };

    std::filesystem::path assets;

    AssetID<Scene> initialScene;

    Editor editor;

    Renderer renderer;
};
