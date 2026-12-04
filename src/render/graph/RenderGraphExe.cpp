#include "render/graph/RenderGraphExe.h"

#include "editor/PassEditor.h"

void RenderGraphExe::execute(RenderContext* context, RenderPassRefreshFlags refreshFlags, glm::uvec2 defaultTexDims)
{
    for (const auto& entry : passes)
        entry.pass->execute(context, RenderData{entry.ports, resources, refreshFlags, defaultTexDims});
}

void RenderGraphExe::renderUI(Gui::Widgets& widgets, RenderPassOptions& options)
{
    for (const auto& entry : passes)
        pass_editor::draw(*entry.pass, widgets, options);
}

rhi::ComPtr<rhi::IResource> RenderGraphExe::getResource(std::string_view name) const
{
    return rhi::ComPtr<rhi::IResource>{resources.resource(*resources.findSlot(name))};
}
