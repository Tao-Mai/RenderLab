#pragma once

#include "core/utils/NonCopyable.h"

class Engine final : private NonCopyable
{
public:
    [[nodiscard]] static Engine& get()
    {
        static Engine instance;

        return instance;
    }

    void init();
    void run();
    void shutdown();

private:
    Engine() = default;
    ~Engine() = default;
};
