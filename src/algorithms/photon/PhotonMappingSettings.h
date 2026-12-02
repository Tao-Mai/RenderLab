#pragma once

#include "core/Logger.h"

#include <cmath>
#include <cstdint>

struct PhotonMappingSettings
{
    static constexpr uint32_t kMaxPathLength      = 20;
    static constexpr uint32_t kMaxPhotonsPerFrame = 262144;
    static constexpr float    kMinGatherRadius    = 0.0001f;
    static constexpr float    kMaxGatherRadius    = 1.0f;

    uint32_t maxPathLength   = 8;
    uint32_t photonsPerFrame = 65536;
    float    gatherRadius    = 0.01f;  // Fraction of the scene bounding sphere radius.

    bool operator==(const PhotonMappingSettings&) const = default;

    void validate() const
    {
        CHECK(maxPathLength >= 2 && maxPathLength <= kMaxPathLength);
        CHECK(photonsPerFrame >= 1 && photonsPerFrame <= kMaxPhotonsPerFrame);
        CHECK(std::isfinite(gatherRadius) && gatherRadius >= kMinGatherRadius && gatherRadius <= kMaxGatherRadius);
    }
};
