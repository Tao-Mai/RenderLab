#pragma once

#include "core/Logger.h"

#include <cmath>
#include <cstdint>

enum class GradientReconstruction
{
    L2,
    L1,
    Primal,
};

struct GdMltSettings
{
    static constexpr uint32_t kMaxPathLength        = 20;
    static constexpr uint32_t kMaxChains            = 65536;
    static constexpr uint32_t kMaxBootstrapSamples  = 1048576;
    static constexpr uint32_t kMaxMutationsPerFrame = 256;
    static constexpr uint32_t kMaxSolverIterations  = 1024;
    static constexpr uint32_t kMaxIrlsIterations    = 16;

    uint32_t               maxPathLength        = 8;
    uint32_t               chainCount           = 4096;
    uint32_t               bootstrapSamples     = 65536;
    uint32_t               mutationsPerFrame    = 16;
    uint32_t               seed                 = 1;
    bool                   separateDirect       = true;
    float                  largeStepProbability = 0.3f;
    float                  minStep              = 1.0f / 1024.0f;
    float                  maxStep              = 1.0f / 16.0f;
    float                  alpha                = 0.2f;
    GradientReconstruction reconstruction       = GradientReconstruction::L1;
    uint32_t               solverIterations     = 128;
    uint32_t               irlsIterations       = 4;
    float                  irlsEpsilon          = 0.001f;

    bool operator==(const GdMltSettings&) const = default;

    void validate() const
    {
        CHECK(maxPathLength >= 1 && maxPathLength <= kMaxPathLength);
        CHECK(chainCount >= 1 && chainCount <= kMaxChains);
        CHECK(bootstrapSamples >= 1 && bootstrapSamples <= kMaxBootstrapSamples);
        CHECK(mutationsPerFrame >= 1 && mutationsPerFrame <= kMaxMutationsPerFrame);
        CHECK(largeStepProbability > 0.0f && largeStepProbability <= 1.0f);
        CHECK(minStep > 0.0f && minStep <= maxStep && maxStep <= 0.5f);
        CHECK(alpha >= 0.01f && alpha <= 4.0f);
        CHECK(solverIterations >= 1 && solverIterations <= kMaxSolverIterations);
        CHECK(irlsIterations >= 1 && irlsIterations <= kMaxIrlsIterations);
        CHECK(std::isfinite(irlsEpsilon) && irlsEpsilon > 0.0f);
    }
};
