#pragma once

#include <slang-rhi.h>

#include <cstdint>

inline constexpr uint32_t kMaxFramesInFlight = 2;

class RenderResourceManager;
class ShaderManager;

struct RenderContext
{
    rhi::ICommandEncoder*  commands      = nullptr;
    ShaderManager*         shaderManager = nullptr;
    RenderResourceManager* resources     = nullptr;
    uint32_t               frameIndex    = 0;
    float                  deltaSeconds  = 0.0f;
};
