#pragma once

#include "core/utils/NonCopyable.h"
#include "scene/Scene.h"

#include <cstdint>
#include <optional>

class EditorUI : private NonCopyable
{
public:
    EditorUI() = default;
    EditorUI(EditorUI&&) = delete;

    void beginFrame(bool showObjectList);
    void drawSceneList() const;
    [[nodiscard]] std::optional<Scene::ID> drawControls();
    void endFrame();

    [[nodiscard]] bool wantsInput() const;

private:
    uint32_t      editorDockId    = 0;
    uint32_t      hierarchyDockId = 0;

    double   fpsElapsedSeconds = 0.0;
    uint32_t fpsFrameCount      = 0;
    float    displayedFps       = 0.0f;
};
