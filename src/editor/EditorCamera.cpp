#include "editor/EditorCamera.h"

#include "core/Window.h"
#include "scene/SceneManager.h"

#include <algorithm>
#include <GLFW/glfw3.h>
#include <glm/geometric.hpp>
#include <tuple>
#include <utility>

void EditorCamera::setLooking(bool enabled)
{
    Window::get().setCursorCaptured(enabled);

    looking = enabled;
    if (looking)
        std::tie(previousMouseX, previousMouseY) = Window::get().cursorPosition();
}

void EditorCamera::resetNavigation()
{
    if (looking)
        setLooking(false);

    freeMovement = false;
    freeMovementToggleRequested = false;
    inputEnabled = true;
    scrollOffset = 0.0;
}

void EditorCamera::tick(float deltaTime)
{
    auto* handle = Window::get().nativeHandle();
    const bool toggleFreeMovement = std::exchange(freeMovementToggleRequested, false);
    if (inputEnabled && toggleFreeMovement)
        freeMovement = !freeMovement;

    const bool rightMouseHeld = glfwGetMouseButton(handle, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
    const bool navigationRequested = freeMovement || (rightMouseHeld && (inputEnabled || looking));
    if (navigationRequested != looking)
        setLooking(navigationRequested);

    const auto scroll = static_cast<float>(std::exchange(scrollOffset, 0.0));
    if (!looking)
        return;

    auto& camera = SceneManager::get().scene().camera;
    const auto [x, y] = Window::get().cursorPosition();
    camera.yaw += static_cast<float>(x - previousMouseX) * camera.mouseSensitivity;
    camera.pitch = std::clamp(camera.pitch - static_cast<float>(y - previousMouseY) * camera.mouseSensitivity, -89.0f, 89.0f);
    previousMouseX = x;
    previousMouseY = y;
    camera.fieldOfView =
        std::clamp(camera.fieldOfView - scroll * 2.0f, 20.0f, 90.0f);

    const auto pressed = [handle](int key) { return glfwGetKey(handle, key) == GLFW_PRESS; };
    glm::vec3 direction{0.0f};
    if (pressed(GLFW_KEY_W))
        direction += camera.forward();
    if (pressed(GLFW_KEY_S))
        direction -= camera.forward();
    if (pressed(GLFW_KEY_D))
        direction += camera.right();
    if (pressed(GLFW_KEY_A))
        direction -= camera.right();
    if (pressed(GLFW_KEY_E))
        direction += camera.up();
    if (pressed(GLFW_KEY_Q))
        direction -= camera.up();
    if (glm::dot(direction, direction) == 0.0f)
        return;

    const bool sprint = pressed(GLFW_KEY_LEFT_SHIFT) || pressed(GLFW_KEY_RIGHT_SHIFT);
    const float speed = camera.speed * (sprint ? camera.sprintMultiplier : 1.0f);
    camera.position += glm::normalize(direction) * speed * std::clamp(deltaTime, 0.0f, 0.1f);
}
