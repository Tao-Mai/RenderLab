#include "editor/Editor.h"

#include "core/Config.h"
#include "core/Window.h"
#include "render/Renderer.h"
#include "scene/SceneManager.h"

#include <GLFW/glfw3.h>

#ifdef _WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <imm.h>
#endif

void Editor::init()
{
    editorCamera.emplace();
    ui.emplace();

    auto* handle = Window::get().nativeHandle();
    glfwSetWindowSizeCallback(handle, [](GLFWwindow*, int width, int height) { Editor::get().onWindowResized(width, height); });
    glfwSetKeyCallback(handle, [](GLFWwindow*, int key, int, int action, int modifiers)
    {
        if (action != GLFW_PRESS || modifiers != 0)
            return;

        if (key == GLFW_KEY_ESCAPE)
            Window::get().requestClose();
        else if (key == GLFW_KEY_V)
            Editor::get().camera().requestFreeMovementToggle();
    });
    glfwSetScrollCallback(handle, [](GLFWwindow*, double, double yOffset)
    {
        Editor::get().camera().addScrollOffset(yOffset);
    });

    backend.init();

#ifdef _WIN32
    if (HWND hwnd = glfwGetWin32Window(handle))
        previousImeContext = ImmAssociateContext(hwnd, nullptr);
#endif
}

void Editor::onWindowResized(int width, int height)
{
    if (width <= 0 || height <= 0)
        return;

    auto& settings  = ConfigManager::get().settings.editor;
    settings.width  = width;
    settings.height = height;
}

void Editor::shutdown() noexcept
{
    Renderer::get().waitIdle();

    editorCamera->resetNavigation();
    ui.reset();
    backend.shutdown();

    auto* handle = Window::get().nativeHandle();
    glfwSetWindowSizeCallback(handle, nullptr);
    glfwSetKeyCallback(handle, nullptr);
    glfwSetScrollCallback(handle, nullptr);
    editorCamera.reset();
    pendingSceneId.reset();

#ifdef _WIN32
    if (previousImeContext)
    {
        if (HWND hwnd = glfwGetWin32Window(handle))
            ImmAssociateContext(hwnd, static_cast<HIMC>(previousImeContext));
        previousImeContext = nullptr;
    }
#endif
}

void Editor::render(const SurfaceFrame& frame)
{
    backend.beginFrame();
    ui->beginFrame(ConfigManager::get().settings.editor.showSceneObjects);

    ui->drawSceneList();
    pendingSceneId = ui->drawControls();
    ui->endFrame();

    backend.render(frame);
}

void Editor::tick(float deltaTime)
{
    if (pendingSceneId)
    {
        SceneManager::get().load(*pendingSceneId);
        editorCamera->resetNavigation();
        pendingSceneId.reset();
    }

    editorCamera->setInputEnabled(editorCamera->isNavigationActive() || !ui->wantsInput());
    editorCamera->tick(deltaTime);
}
