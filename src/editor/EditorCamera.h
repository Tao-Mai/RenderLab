#pragma once

#include "core/utils/NonCopyable.h"

class EditorCamera : private NonCopyable
{
public:
    EditorCamera() = default;

    EditorCamera(EditorCamera&&) = delete;

    void tick(float deltaTime);
    void resetNavigation();
    void requestFreeMovementToggle() { freeMovementToggleRequested = true; }
    void addScrollOffset(double offset) { scrollOffset += offset; }
    void setInputEnabled(bool enabled) { inputEnabled = enabled; }

    [[nodiscard]] bool                      isNavigationActive() const { return looking; }

private:
    void setLooking(bool enabled);

    bool                inputEnabled   = true;
    bool                looking        = false;
    bool                freeMovement   = false;
    bool                freeMovementToggleRequested = false;
    double              scrollOffset = 0.0;
    double              previousMouseX = 0.0;
    double              previousMouseY = 0.0;
};
