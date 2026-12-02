#include "render/Renderer.h"

#include "core/Context.h"
#include "editor/Gui.h"
#include "editor/PassEditor.h"

void Renderer::renderUI(const PassEditorContext& input)
{
    auto& ctx = context();
    auto& settings = ctx.config.renderer;
    Gui::Widgets widgets(ctx.config.editor.uiExpanded);
    widgets.dropdown(
        "Render graph", settings.graph,
        {"Minimal", "ReSTIR", "BDPT", "Photon Mapping", "Path Reuse", "Gradient-Domain MLT", "Image-Space Control Variates"}
    );

    auto& configuration = settings.graphs.get(settings.graph);
    const auto& defaults = kDefaultRenderGraphConfigurations.get(settings.graph);
    if (widgets.resetHeader("Graph"))
        configuration = defaults;

    widgets.checkbox("Enable accumulation", configuration.parameters.accumulate);
    widgets.checkbox("Enable HDR", configuration.parameters.hdr);
    widgets.dropdown("Post process", configuration.parameters.postProcess, {"RenderLab", "Falcor"});
    widgets.checkbox("Enable bloom", configuration.parameters.bloom);

    // The selected graph is built on the next render; do not edit it through the previous graph's passes.
    if (settings.graph == appliedGraphType)
        mpRenderGraph->renderUI(input, widgets, configuration.passes);
}
