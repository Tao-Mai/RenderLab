#pragma once

#include "core/utils/NonCopyable.h"
#include "scene/SceneLayer.h"

#include <cstddef>
#include <cstdint>

class SceneManager final : private NonCopyable
{
public:
    [[nodiscard]] static SceneManager& get()
    {
        static SceneManager instance;

        return instance;
    }

    void init();
    void load(const Scene::ID& id);
    void setLayer(SceneLayer::ID id);
    void captureCamera();
    void loadCamera(std::size_t captureIndex);
    void shutdown() noexcept;

    [[nodiscard]] Scene& scene() noexcept { return activeScene; }
    [[nodiscard]] const SceneLayer::ID& layerId() const noexcept { return activeLayer; }
    [[nodiscard]] uint64_t sceneGeneration() const { return generation; }

private:
    SceneManager() = default;
    ~SceneManager() = default;

    void applyLayer(SceneLayer::ID id);

    Scene          activeScene;
    SceneLayer::ID activeLayer;

    std::size_t baseObjectCount = 0;
    std::size_t baseLightCount = 0;

    uint64_t generation = 0;
};
