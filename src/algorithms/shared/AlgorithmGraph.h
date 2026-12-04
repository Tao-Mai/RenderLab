#pragma once

#include "render/graph/RenderGraph.h"

#include <string_view>

enum class PostProcessPipeline
{
    RenderLab,
    Falcor,
};

struct DisplayOutputSettings
{
    bool                hdr         = true;
    PostProcessPipeline postProcess = PostProcessPipeline::RenderLab;
    bool                bloom       = true;

    bool renderUI(Gui::Widgets& widgets);
    bool operator==(const DisplayOutputSettings&) const = default;
};

struct SampleOutputSettings
{
    bool                  accumulate = true;
    DisplayOutputSettings display;

    bool renderUI(Gui::Widgets& widgets);
    bool operator==(const SampleOutputSettings&) const = default;
};

void addSampleOutput(RenderGraph& graph, const SampleOutputSettings& settings, std::string_view color);
void addDisplayOutput(RenderGraph& graph, const DisplayOutputSettings& settings, std::string_view color);
