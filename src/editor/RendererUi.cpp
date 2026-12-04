#include "render/Renderer.h"

#include "algorithms/AlgorithmRegistry.h"
#include "core/Config.h"
#include "editor/Gui.h"

#include <imgui.h>

void Renderer::renderUI()
{
    auto&        config   = ConfigManager::get().settings;
    auto&        settings = config.renderer;
    Gui::Widgets widgets(config.editor.uiExpanded);
    if (ImGui::BeginCombo("Render graph", findAlgorithmGraph(settings.graph)->label))
    {
        for (const auto& graph : algorithmGraphs())
        {
            const bool selected = settings.graph == graph.id;
            if (ImGui::Selectable(graph.label, selected))
                settings.graph = graph.id;
            if (selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    if (settings.graph == appliedGraphId)
        renderGraph->renderUI(widgets, settings.current());
}
