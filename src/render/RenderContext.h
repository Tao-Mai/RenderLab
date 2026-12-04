#pragma once

#include <slang-rhi.h>

class RenderResourceManager;
class ShaderManager;

struct RenderContext
{
    rhi::ICommandEncoder*  commands      = nullptr;
    ShaderManager*         shaderManager = nullptr;
    RenderResourceManager* resources     = nullptr;
    float                  deltaSeconds  = 0.0f;
};
