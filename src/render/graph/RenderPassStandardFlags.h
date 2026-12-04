#pragma once

#include <slang-rhi.h>

#include <cstdint>

enum class RenderPassRefreshFlags : uint32_t
{
    None                 = 0,
    RenderOptionsChanged = 1 << 1,
};
SLANG_RHI_ENUM_CLASS_OPERATORS(RenderPassRefreshFlags);
