#pragma once

#include "core/utils/NonCopyable.h"
#include "editor/EditorBackend.h"
#include "editor/EditorCamera.h"
#include "editor/EditorUi.h"

#include <cstdint>
#include <optional>
#include <slang-rhi.h>

struct SurfaceFrame;

class Editor final : private NonCopyable
{
public:
    [[nodiscard]] static Editor& get()
    {
        static Editor instance;

        return instance;
    }

    void init();
    void tick(float deltaTime);
    EditorCamera& camera() { return *editorCamera; }
    void shutdown() noexcept;

    void render(const SurfaceFrame& frame);

private:
    Editor() = default;
    ~Editor() = default;

    std::optional<EditorCamera> editorCamera;
    EditorBackend               backend;
    std::optional<EditorUI>     ui;
    std::optional<Scene::ID>    pendingSceneId;

#ifdef _WIN32
    void* previousImeContext = nullptr;
#endif

    void onWindowResized(int width, int height);
};
