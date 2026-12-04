#pragma once

#include "algorithms/shared/gradient_reconstruction/GradientReconstructionSettings.h"

#include <cstdint>
#include <rfl/Flatten.hpp>

struct GdMltSettings
{
    static constexpr uint32_t kMaxPathLength        = 20;
    static constexpr uint32_t kMaxChains            = 65536;
    static constexpr uint32_t kMaxBootstrapSamples  = 1048576;
    static constexpr uint32_t kMaxMutationsPerFrame = 256;

    bool                                         accumulate           = true;
    uint32_t                                     maxPathLength        = 8;
    uint32_t                                     chainCount           = 4096;
    uint32_t                                     bootstrapSamples     = 65536;
    uint32_t                                     mutationsPerFrame    = 16;
    uint32_t                                     seed                 = 1;
    bool                                         separateDirect       = true;
    float                                        largeStepProbability = 0.3f;
    float                                        minStep              = 1.0f / 1024.0f;
    float                                        maxStep              = 1.0f / 16.0f;
    rfl::Flatten<GradientReconstructionSettings> solverSettings{
        GradientReconstructionSettings{.solverIterations = 128, .irlsIterations = 4}
    };

    bool operator==(const GdMltSettings&) const = default;

    void validate() const
    {
        CHECK(maxPathLength >= 1 && maxPathLength <= kMaxPathLength);
        CHECK(chainCount >= 1 && chainCount <= kMaxChains);
        CHECK(bootstrapSamples >= 1 && bootstrapSamples <= kMaxBootstrapSamples);
        CHECK(mutationsPerFrame >= 1 && mutationsPerFrame <= kMaxMutationsPerFrame);
        CHECK(largeStepProbability > 0.0f && largeStepProbability <= 1.0f);
        CHECK(minStep > 0.0f && minStep <= maxStep && maxStep <= 0.5f);
        solverSettings->validate();
    }
};
