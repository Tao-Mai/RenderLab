#include "editor/PassEditor.h"

#include "render/graph/RenderPass.h"

void pass_editor::draw(
    const RenderPass& pass, const PassEditorContext& context, Gui::Widgets& widgets, RenderPassOptions& options
)
{
    const auto draw = pass.getSettingsBinding().drawEditor;
    if (!draw)
        return;

    const auto section = widgets.section(pass.getName().c_str());
    if (!section)
        return;

    draw(pass, context, widgets, options);
}
