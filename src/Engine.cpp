#include "Engine.h"

#include "asset/AssetManager.h"
#include "core/Config.h"
#include "core/Window.h"
#include "core/utils/Timer.h"
#include "editor/Editor.h"
#include "render/Renderer.h"
#include "scene/SceneManager.h"

#include <cstdint>

void Engine::init()
{
    ConfigManager::get().init();
    Window::get().init();
    AssetManager::get().init();
    SceneManager::get().init();
    Renderer::get().init();
    Editor::get().init();
}

void Engine::shutdown()
{
    Editor::get().shutdown();
    Renderer::get().shutdown();
    SceneManager::get().shutdown();
    AssetManager::get().shutdown();
    Window::get().shutdown();
    ConfigManager::get().shutdown();
}

void Engine::run()
{
    auto& window   = Window::get();
    auto& renderer = Renderer::get();
    auto& editor   = Editor::get();
    Timer deltaTimer;

    while (!window.shouldClose())
    {
        const auto [width, height] = window.framebufferSize();
        if (width == 0 || height == 0)
        {
            window.waitEvents();
            deltaTimer.reset();
            continue;
        }

        renderer.syncSurface(static_cast<uint32_t>(width), static_cast<uint32_t>(height));

        const float deltaTime = deltaTimer.restartSeconds();
        editor.tick(deltaTime);

        if (auto frame = renderer.beginFrame())
        {
            renderer.renderScene(*frame, deltaTime);
            editor.render(*frame);
            renderer.present(*frame);
        }

        window.pollEvents();
    }
}
