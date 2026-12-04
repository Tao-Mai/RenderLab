#include "algorithms/gdmlt/GdMltPass.h"

#include <format>

bool GdMltPass::drawSettings(
    Gui::Widgets& widgets, GdMltSettings& edited, const GdMltPass& pass
)
{
    widgets.text(std::format("Accumulated mutation frames: {}", pass.settings.accumulate ? pass.frameIndex : 1));
    bool changed = widgets.checkbox("Accumulate samples", edited.accumulate);
    changed |= widgets.slider("Max path length", edited.maxPathLength, 1u, GdMltSettings::kMaxPathLength);
    widgets.tooltip("Number of edges from the camera to the light, including the camera edge.");
    changed |= widgets.checkbox("Separate direct illumination", edited.separateDirect);
    widgets.tooltip(
        "Trace primary emission and direct illumination per pixel; use MLT for indirect paths, as in the paper "
        "experiments."
    );
    changed |= widgets.slider("Chains", edited.chainCount, 1u, GdMltSettings::kMaxChains);
    changed |= widgets.slider("Bootstrap samples", edited.bootstrapSamples, 1u, GdMltSettings::kMaxBootstrapSamples);
    changed |=
        widgets.slider("Mutations per frame", edited.mutationsPerFrame, 1u, GdMltSettings::kMaxMutationsPerFrame);
    changed |= widgets.slider("Large step probability", edited.largeStepProbability, 0.01f, 1.0f);
    changed |= widgets.slider("Minimum mutation step", edited.minStep, 0.00001f, edited.maxStep);
    changed |= widgets.slider("Maximum mutation step", edited.maxStep, edited.minStep, 0.5f);
    changed |= widgets.slider("Primal weight (alpha)", edited.solverSettings->alpha, 0.01f, 4.0f);
    widgets.tooltip("Shared by the gradient sampling target and screened Poisson reconstruction.");

    return changed;
}
