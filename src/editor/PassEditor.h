#pragma once

#include "editor/Gui.h"

class RenderPass;
class RenderPassOptions;

namespace pass_editor
{
void draw(const RenderPass& pass, Gui::Widgets& widgets, RenderPassOptions& options);
}
