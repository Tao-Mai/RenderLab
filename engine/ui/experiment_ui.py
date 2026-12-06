import math
from typing import Any

from imgui_bundle import imgui
from pydantic import BaseModel

from engine.algorithms.shared.pipeline import AlgorithmPipeline
from engine.experiment import (
    ExperimentDefinition,
    ExperimentResult,
    ExperimentSession,
    RunStatus,
    StageResult,
)
from engine.gpu import CompareMode, ImagePreview
from engine.ui.actions import EditorActions, StartExperiment
from engine.ui.pipeline_ui import drawOptions


kPlotHeight = 96.0
kPlotColors = (
    imgui.ImVec4(0.32, 0.72, 1.0, 1.0), imgui.ImVec4(1.0, 0.66, 0.32, 1.0),
    imgui.ImVec4(0.48, 0.84, 0.58, 1.0), imgui.ImVec4(0.80, 0.59, 0.95, 1.0),
)
kErrorScaleMin = 0.25
kErrorScaleMax = 64.0
kCompareModes = tuple(CompareMode)
kCompareModeLabels = [mode.value for mode in kCompareModes]


def _drawMetricPlot(series: dict[str, list[tuple[float, float]]]):
    points = [point for samples in series.values() for point in samples]
    if len(points) < 2:
        return

    maxTime = max(seconds for seconds, _ in points)
    minValue = min(value for _, value in points)
    maxValue = max(value for _, value in points)
    imgui.dummy(imgui.ImVec2(max(imgui.get_content_region_avail().x, 1.0), kPlotHeight))
    origin, end = imgui.get_item_rect_min(), imgui.get_item_rect_max()
    draw = imgui.get_window_draw_list()
    draw.add_rect_filled(origin, end, imgui.get_color_u32(imgui.Col_.frame_bg))

    for index, (name, samples) in enumerate(series.items()):
        tint = kPlotColors[index % len(kPlotColors)]
        color = imgui.get_color_u32(tint)
        previous = None
        for seconds, value in samples:
            x = seconds / maxTime if maxTime else 0.0
            y = (value - minValue) / (maxValue - minValue) if maxValue != minValue else 0.5
            point = imgui.ImVec2(origin.x + x * (end.x - origin.x), end.y - y * (end.y - origin.y))
            if previous is not None:
                draw.add_line(previous, point, color)
            draw.add_circle_filled(point, 2.0, color)
            previous = point
        imgui.text_colored(tint, name)
    imgui.text(f"0 to {maxTime:.3g} GPU s | {minValue:.4g} to {maxValue:.4g}")


class ExperimentPanel:
    def __init__(self):
        self._pipelineId = ""
        self._experimentsByPipeline: dict[str, list[tuple[ExperimentDefinition[Any, Any], BaseModel]]] = {}
        self._definitionIndexByPipeline: dict[str, int] = {}
        self._showOutput = False
        self._selectedStage = ""
        self._selectedMetric = ""
        self._compareMode: CompareMode = CompareMode.Off
        self._splitPosition = 0.5
        self._errorScale = 4.0
        self.feedback = ""

    def viewStarted(self):
        self._showOutput = True
        self._selectedStage = ""
        self._selectedMetric = ""
        self.feedback = ""

    def hidePreview(self):
        self._showOutput = False

    def _visibleResult(self, pipelineId: str, session: ExperimentSession) -> ExperimentResult | None:
        result = session.result
        if result is None or result.pipelineId != pipelineId:
            return None
        return result

    def _selectedResult(self, result: ExperimentResult) -> StageResult | None:
        ready = [stage for stage in result.stages.values() if stage.pixels is not None]
        if not ready:
            return None
        return next((stage for stage in ready if stage.name == self._selectedStage), ready[-1])

    def preview(self, pipelineId: str, session: ExperimentSession) -> ImagePreview | None:
        result = self._visibleResult(pipelineId, session)
        if result is None or not self._showOutput:
            return None
        selected = self._selectedResult(result)
        if selected is None:
            return None
        reference = result.stages.get(selected.reference) if selected.reference is not None else None
        return ImagePreview(
            selected.pixels, reference.pixels if reference is not None else None,
            self._compareMode, self._splitPosition, self._errorScale,
        )

    def _ensurePipelineState(self, pipeline: AlgorithmPipeline):
        pipelineId = pipeline.configId
        if pipelineId not in self._experimentsByPipeline:
            self._experimentsByPipeline[pipelineId] = [
                (definition, definition.settingsType()) for definition in pipeline.experiments()
            ]
            self._definitionIndexByPipeline[pipelineId] = 0
        if pipelineId != self._pipelineId:
            self._pipelineId = pipelineId
            self._selectedMetric = ""
            self.feedback = ""

    def draw(self, pipeline: AlgorithmPipeline, session: ExperimentSession, actions: EditorActions):
        self._ensurePipelineState(pipeline)
        if not imgui.collapsing_header("Experiment", imgui.TreeNodeFlags_.default_open):
            return

        experiments = self._experimentsByPipeline[pipeline.configId]
        definitionIndex = self._definitionIndexByPipeline[pipeline.configId]
        visibleResult = self._visibleResult(pipeline.configId, session)

        imgui.push_id("ExperimentPanel")
        try:
            imgui.begin_disabled(session.running)
            if experiments:
                if len(experiments) > 1:
                    _, definitionIndex = imgui.combo(
                        "Experiment", definitionIndex, [definition.name for definition, _ in experiments]
                    )
                    self._definitionIndexByPipeline[pipeline.configId] = definitionIndex
                else:
                    imgui.text_unformatted(experiments[0][0].name)

                definition, settings = experiments[definitionIndex]
                drawOptions(settings)
                if imgui.button("Start experiment"):
                    actions.startExperiment = StartExperiment(definition, settings)
            else:
                imgui.text_disabled("This pipeline has no experiment definitions.")
            imgui.end_disabled()

            if visibleResult is not None:
                imgui.text_wrapped(f"{visibleResult.name} | {session.status.value}")
                if session.detail:
                    imgui.text_wrapped(session.detail)
                stage = session.activeStage
                if stage is not None:
                    if imgui.button("Cancel experiment"):
                        actions.cancelExperiment = True
                    progress = session.progress
                    label = (
                        stage.name
                        if progress is None
                        else f"{stage.name} | {progress.work} {progress.unit}"
                    )
                    imgui.text_unformatted(label)

                self._drawResults(visibleResult)
                if session.status is RunStatus.Completed and imgui.button("Save experiment"):
                    actions.saveExperiment = True

            if self.feedback:
                imgui.text_wrapped(self.feedback)
        finally:
            imgui.pop_id()

    def _drawResults(self, result: ExperimentResult):
        ready = [stage for stage in result.stages.values() if stage.pixels is not None]
        if not ready:
            return

        _, self._showOutput = imgui.checkbox("Show experiment output", self._showOutput)
        if self._showOutput:
            names = ["Latest", *(stage.name for stage in ready)]
            selected = names.index(self._selectedStage) if self._selectedStage in names else 0
            _, index = imgui.combo("Image", selected, names)
            self._selectedStage = names[index] if index else ""
            if self._selectedResult(result).reference is not None:
                self._drawCompareControls()

        metrics: dict[str, dict[str, list[tuple[float, float]]]] = {}
        for stage in ready:
            latest = stage.checkpoints[-1]
            imgui.text_unformatted(f"{stage.name} | {latest.work} {latest.unit} | {latest.gpuSeconds:.3f} GPU s")
            for name, value in latest.metrics.items():
                imgui.text_unformatted(f"{name}  {value:.5g}" if value is not None else f"{name}  —")
            for point in stage.checkpoints:
                for name, value in point.metrics.items():
                    if value is not None and math.isfinite(value):
                        metrics.setdefault(name, {}).setdefault(stage.name, []).append((point.gpuSeconds, value))

        if metrics:
            names = list(metrics)
            index = names.index(self._selectedMetric) if self._selectedMetric in names else 0
            _, index = imgui.combo("Plot metric", index, names)
            self._selectedMetric = names[index]
            _drawMetricPlot(metrics[self._selectedMetric])

    def _drawCompareControls(self):
        _, modeIndex = imgui.combo(
            "Compare to reference", kCompareModes.index(self._compareMode), kCompareModeLabels
        )
        self._compareMode = kCompareModes[modeIndex]
        if self._compareMode is CompareMode.Split:
            _, self._splitPosition = imgui.slider_float("Split", self._splitPosition, 0.0, 1.0)
        elif self._compareMode is not CompareMode.Off:
            _, self._errorScale = imgui.slider_float(
                "Scale", self._errorScale, kErrorScaleMin, kErrorScaleMax, "%.2f", imgui.SliderFlags_.logarithmic,
            )
