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

struct GradientReconstructionSettings
{
    static constexpr uint32_t kMaxSolverIterations = 1024;
    static constexpr uint32_t kMaxIrlsIterations   = 16;

    float                  alpha            = 0.2f;
    GradientReconstruction reconstruction   = GradientReconstruction::L1;
    uint32_t               solverIterations = 32;
    uint32_t               irlsIterations   = 3;
    float                  irlsEpsilon      = 0.001f;

    bool operator==(const GradientReconstructionSettings&) const = default;

    void validate() const
    {
        CHECK(alpha >= 0.01f && alpha <= 4.0f);
        CHECK(solverIterations >= 1 && solverIterations <= kMaxSolverIterations);
        CHECK(irlsIterations >= 1 && irlsIterations <= kMaxIrlsIterations);
        CHECK(std::isfinite(irlsEpsilon) && irlsEpsilon > 0.0f);
    }
};
