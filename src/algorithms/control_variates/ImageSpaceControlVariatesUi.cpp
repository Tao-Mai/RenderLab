#include "algorithms/control_variates/ImageSpaceControlVariatesPass.h"

#include <format>

namespace
{
constexpr uint32_t kHalfCount = 2;
}  // namespace

bool ImageSpaceControlVariatesPass::drawSettings(
    Gui::Widgets&                        widgets,
    ImageSpaceControlVariatesSettings&   edited,
    const ImageSpaceControlVariatesPass& pass
)
{
    bool changed = widgets.checkbox("Accumulate samples", edited.accumulate);
    changed |= widgets.dropdown("Application", edited.mode, {"Gradient domain", "Re-rendering"});
    if (edited.mode == ControlVariatesMode::GradientDomain)
        changed |= widgets.dropdown(
            "Reconstruction",
            edited.reconstruction,
            {"Weighted CV", "Uniform CV", "Cross-weighted CV", "Primal", "Weighted Poisson"}
        );
    else
    {
        if (edited.reconstruction == ControlVariatesReconstruction::WeightedPoisson)
            edited.reconstruction = ControlVariatesReconstruction::Weighted;
        changed |= widgets.dropdown(
            "Reconstruction",
            edited.reconstruction,
            {"Weighted CV", "Uniform combination", "Cross-weighted CV", "Primal"}
        );
    }
    widgets.tooltip("Cross-weighting uses independent half-buffer statistics. Linear HDR values remain unclamped.");
    changed |= widgets.slider("Max bounces", edited.maxBounces, 0u, ImageSpaceControlVariatesSettings::kMaxBounces);

    uint32_t samplePairs = edited.samplesPerFrame / kHalfCount;
    if (widgets.slider(
            "Sample pairs per frame",
            samplePairs,
            2u,
            ImageSpaceControlVariatesSettings::kMaxSamplesPerFrame / kHalfCount
        ))
    {
        edited.samplesPerFrame = samplePairs * kHalfCount;
        changed                = true;
    }

    if (edited.mode == ControlVariatesMode::GradientDomain)
    {
        changed |= widgets.slider(
            "Reconstruction iterations",
            edited.iterations,
            0u,
            ImageSpaceControlVariatesSettings::kMaxIterations
        );
        changed |= widgets.slider("Variance decay epsilon", edited.varianceEpsilon, 0.001f, 0.1f);
        if (edited.reconstruction == ControlVariatesReconstruction::WeightedPoisson)
            changed |= widgets.slider("Poisson screening", edited.poissonAlpha, 0.01f, 1.0f);
        widgets.text(std::format("Accumulated samples: {}", pass.sampleCount));
    }
    else
    {
        uint32_t controlPairs = edited.controlSamples / kHalfCount;
        if (widgets.slider(
                "Control sample pairs",
                controlPairs,
                2u,
                ImageSpaceControlVariatesSettings::kMaxControlSamples / kHalfCount
            ))
        {
            edited.controlSamples = controlPairs * kHalfCount;
            changed               = true;
        }
        changed |= widgets.checkbox("Prefilter variances", edited.prefilter);
        widgets.text(std::format("Control samples: {} / {}", pass.controlSampleCount, edited.controlSamples));
        widgets.text(
            pass.editedMaterials                                   ? "Re-rendering edited materials"
                : pass.controlSampleCount >= edited.controlSamples ? "Control ready: edit scene materials"
                                                                   : "Rendering control image"
        );
    }

    return changed;
}
