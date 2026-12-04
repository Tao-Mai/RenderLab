#pragma once

#include "core/utils/NonCopyable.h"

#include <utility>

struct GLFWwindow;

class Window final : private NonCopyable
{
public:
    [[nodiscard]] static Window& get()
    {
        static Window instance;

        return instance;
    }

    void init();
    void shutdown() noexcept;

    void pollEvents();
    void waitEvents();
    [[nodiscard]] bool shouldClose() const;
    void requestClose();

    [[nodiscard]] std::pair<int, int> size() const;
    [[nodiscard]] std::pair<int, int> framebufferSize() const;

    [[nodiscard]] std::pair<double, double> cursorPosition() const;
    void setCursorCaptured(bool captured);

    [[nodiscard]] GLFWwindow* nativeHandle() const { return handle; }

private:
    Window() = default;
    ~Window() = default;

    GLFWwindow* handle = nullptr;
};
