#pragma once

#include "core/Logger.h"

#include <cstdint>

struct PssMltSettings
{
    static constexpr uint32_t kMaxBounces           = 20;
    static constexpr uint32_t kMaxChains            = 65536;
    static constexpr uint32_t kMaxBootstrapSamples  = 1048576;
    static constexpr uint32_t kMaxMutationsPerFrame = 256;

    bool     accumulate           = true;
    uint32_t maxBounces           = 8;  // Indirect bounces, as in MinimalPathTracer.
    uint32_t chainCount           = 4096;
    uint32_t bootstrapSamples     = 65536;
    uint32_t mutationsPerFrame    = 16;
    uint32_t seed                 = 1;
    bool     useRussianRoulette   = true;
    float    largeStepProbability = 0.3f;
    float    minStep              = 1.0f / 1024.0f;
    float    maxStep              = 1.0f / 64.0f;
    bool     combineLargeSteps    = true;  // Balance MIS between MLT and independent proposals.

    bool operator==(const PssMltSettings&) const = default;

    void validate() const
    {
        CHECK(maxBounces <= kMaxBounces);
        CHECK(chainCount >= 1 && chainCount <= kMaxChains);
        CHECK(bootstrapSamples >= 1 && bootstrapSamples <= kMaxBootstrapSamples);
        CHECK(mutationsPerFrame >= 1 && mutationsPerFrame <= kMaxMutationsPerFrame);
        CHECK(largeStepProbability > 0.0f && largeStepProbability <= 1.0f);
        CHECK(minStep > 0.0f && minStep <= maxStep && maxStep <= 0.5f);
    }
};
