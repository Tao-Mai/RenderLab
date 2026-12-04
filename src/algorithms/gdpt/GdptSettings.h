#pragma once

#include "core/Logger.h"

#include <cstdint>

struct GdptSettings
{
    static constexpr uint32_t kMaxBounces         = 20;
    static constexpr uint32_t kMaxSamplesPerFrame = 64;

    bool     accumulate         = true;
    uint32_t maxBounces         = 6;
    uint32_t samplesPerFrame    = 1;
    float    roughnessThreshold = 0.2f;

    bool operator==(const GdptSettings&) const = default;

    void validate() const
    {
        CHECK(maxBounces <= kMaxBounces);
        CHECK(samplesPerFrame >= 1 && samplesPerFrame <= kMaxSamplesPerFrame);
        CHECK(roughnessThreshold >= 0.0f && roughnessThreshold <= 1.0f);
    }
};
