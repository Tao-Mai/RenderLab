#pragma once

#include "core/Logger.h"

#include <cstdint>

struct BdptSettings
{
    static constexpr uint32_t kMaxPathLength = 20;

    uint32_t maxPathLength = 8;
    bool     lightTracing  = true;

    bool operator==(const BdptSettings&) const = default;

    void validate() const { CHECK(maxPathLength >= 1 && maxPathLength <= kMaxPathLength); }
};
