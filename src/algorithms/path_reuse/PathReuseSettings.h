#pragma once

#include "core/Logger.h"

#include <cstdint>

enum class PathReuseGrouping
{
    Tiles,
    NRooks
};

struct PathReuseSettings
{
    static constexpr uint32_t kMaxBounces      = 20;
    static constexpr uint32_t kMaxLightSamples = 16;
    static constexpr uint32_t kGroupSize       = 16;
    static constexpr uint32_t kTileSide        = 4;

    uint32_t          maxBounces   = 6;  // Indirect bounces, as in MinimalPathTracer.
    uint32_t          lightSamples = 1;  // Explicit light samples at the second vertex.
    PathReuseGrouping grouping     = PathReuseGrouping::NRooks;
    bool              reusePaths   = true;
    bool              shiftGroups  = true;

    bool operator==(const PathReuseSettings&) const = default;

    void validate() const
    {
        CHECK(maxBounces <= kMaxBounces);
        CHECK(lightSamples >= 1 && lightSamples <= kMaxLightSamples);
    }
};
