#include "core/Window.h"
#include "core/Config.h"
#include "core/Logger.h"
#include <GLFW/glfw3.h>
#include <tuple>

void Window::init()
{
    auto& settings = ConfigManager::get().settings.editor;

    CHECK(glfwInit() == GLFW_TRUE);
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);

    handle = glfwCreateWindow(settings.width, settings.height, settings.title.c_str(), nullptr, nullptr);
    CHECK(handle, "cannot create {} x {} GLFW window", settings.width, settings.height);

    std::tie(settings.width, settings.height) = size();
    CHECK(settings.width > 0 && settings.height > 0);

    auto* monitor = glfwGetPrimaryMonitor();
    CHECK(monitor);

    int workX, workY, workWidth, workHeight;
    glfwGetMonitorWorkarea(monitor, &workX, &workY, &workWidth, &workHeight);
    int left, top, right, bottom;
    glfwGetWindowFrameSize(handle, &left, &top, &right, &bottom);
    glfwSetWindowPos(
        handle,
        workX + (workWidth - settings.width - left - right) / 2 + left,
        workY + (workHeight - settings.height - top - bottom) / 2 + top
    );
}

void Window::shutdown() noexcept
{
    glfwDestroyWindow(handle);
    handle = nullptr;
    glfwTerminate();
}

void Window::pollEvents() { glfwPollEvents(); }

void Window::waitEvents() { glfwWaitEvents(); }

bool Window::shouldClose() const { return glfwWindowShouldClose(handle) == GLFW_TRUE; }

void Window::requestClose() { glfwSetWindowShouldClose(handle, GLFW_TRUE); }

std::pair<int, int> Window::size() const
{
    int width, height;
    glfwGetWindowSize(handle, &width, &height);

    return {width, height};
}

std::pair<int, int> Window::framebufferSize() const
{
    int width, height;
    glfwGetFramebufferSize(handle, &width, &height);

    return {width, height};
}

std::pair<double, double> Window::cursorPosition() const
{
    double x, y;
    glfwGetCursorPos(handle, &x, &y);

    return {x, y};
}

void Window::setCursorCaptured(bool captured)
{
    glfwSetInputMode(handle, GLFW_CURSOR, captured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
    if (glfwRawMouseMotionSupported() == GLFW_TRUE)
        glfwSetInputMode(handle, GLFW_RAW_MOUSE_MOTION, captured ? GLFW_TRUE : GLFW_FALSE);
}
