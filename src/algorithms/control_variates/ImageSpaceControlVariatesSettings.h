#pragma once

#include "core/Logger.h"

#include <cmath>
#include <cstdint>

enum class ControlVariatesMode
{
    GradientDomain,
    ReRendering,
};

enum class ControlVariatesReconstruction
{
    Weighted,
    Uniform,
    CrossWeighted,
    Primal,
    WeightedPoisson,
};

struct ImageSpaceControlVariatesSettings
{
    static constexpr uint32_t kMaxBounces         = 20;
    static constexpr uint32_t kMaxSamplesPerFrame = 256;
    static constexpr uint32_t kMaxIterations      = 1024;
    static constexpr uint32_t kMaxControlSamples  = 1048576;

    bool                          accumulate      = true;
    ControlVariatesMode           mode            = ControlVariatesMode::GradientDomain;
    ControlVariatesReconstruction reconstruction  = ControlVariatesReconstruction::Weighted;
    uint32_t                      maxBounces      = 6;  // Indirect bounces, as in MinimalPathTracer.
    uint32_t                      samplesPerFrame = 4;  // Even, with at least two samples per independent half.
    uint32_t                      iterations      = 100;
    uint32_t                      seed            = 1;
    uint32_t                      controlSamples  = 256;    // Samples collected before accepting material edits.
    float                         varianceEpsilon = 0.01f;  // Deterministic variance decay, paper Eq. 24.
    float                         poissonAlpha    = 0.2f;   // Screening strength for weighted Poisson reconstruction.
    bool                          prefilter       = true;   // Color-guided variance filtering for re-rendering.

    bool operator==(const ImageSpaceControlVariatesSettings&) const = default;

    void validate() const
    {
        CHECK(maxBounces <= kMaxBounces);
        CHECK(samplesPerFrame >= 4 && samplesPerFrame <= kMaxSamplesPerFrame && samplesPerFrame % 2 == 0);
        CHECK(iterations <= kMaxIterations);
        CHECK(controlSamples >= 4 && controlSamples <= kMaxControlSamples && controlSamples % 2 == 0);
        CHECK(std::isfinite(varianceEpsilon) && varianceEpsilon > 0.0f);
        CHECK(std::isfinite(poissonAlpha) && poissonAlpha > 0.0f);
        CHECK(
            mode != ControlVariatesMode::ReRendering || reconstruction != ControlVariatesReconstruction::WeightedPoisson
        );
    }
};
