from enum import Enum
from time import perf_counter
from typing import Generator

import slangpy as spy

from engine.experiment.definition import (
    ExperimentContext,
    ExperimentDefinition,
    ExperimentStage,
    FrameProgress,
    PipelineOptionsT,
    SettingsT,
    StageProgress,
)
from engine.experiment.results import Checkpoint, ExperimentResult, StageResult, createExperimentResult


class RunStatus(Enum):
    Idle = "Idle"
    Running = "Running"
    Completed = "Completed"
    Cancelled = "Cancelled"
    Failed = "Failed"


class ExperimentSession:
    """Advance experiment stages with one measured submission in flight."""

    def __init__(self, device: spy.Device):
        self.device = device
        self.result: ExperimentResult | None = None
        self.status = RunStatus.Idle
        self.detail = ""
        self.progress: StageProgress | None = None
        self._stages: Generator[ExperimentStage, None, None] | None = None
        self._stage: ExperimentStage | None = None
        self._pending: tuple[int, spy.Texture] | None = None
        self._timing: spy.QueryPool | None = None
        self._frames = 0
        self._gpuSeconds = 0.0

    @property
    def running(self) -> bool:
        return self.status is RunStatus.Running

    @property
    def activeStage(self) -> str | None:
        return self._stage.name if self._stage is not None else None

    def start(
        self,
        definition: ExperimentDefinition[SettingsT, PipelineOptionsT],
        context: ExperimentContext,
        pipelineId: str,
        settings: SettingsT,
        options: PipelineOptionsT,
    ) -> ExperimentResult:
        settingsCopy = settings.model_copy(deep=True)
        optionsCopy = options.model_copy(deep=True)
        result = createExperimentResult(context, pipelineId, definition, settingsCopy)
        stages = definition.stages(context, settingsCopy, optionsCopy)

        try:
            started = perf_counter()
            stage = next(stages, None)
            setupSeconds = perf_counter() - started
            if stage is None:
                raise ValueError("The experiment has no stages")
            self._validateStage(stage, result)
            if self._timing is None:
                self._timing = self.device.create_query_pool(spy.QueryType.timestamp, 2)
            self.cancel()
        except BaseException:
            stages.close()
            raise

        self._stages = stages
        self.result = result
        self.status = RunStatus.Running
        self.detail = ""
        self._beginStage(stage, setupSeconds)
        return result

    def cancel(self, reason: str = ""):
        if self.running:
            self._stop(RunStatus.Cancelled, reason)

    def _stop(self, status: RunStatus, detail: str = ""):
        if self._pending is not None:
            self.device.wait_for_submit(self._pending[0])
        stages = self._stages
        self._pending = None
        self._stage = None
        self._stages = None
        self.progress = None
        self.status = status
        self.detail = detail
        if stages is not None:
            stages.close()

    def _validateStage(self, stage: ExperimentStage, result: ExperimentResult):
        if stage.name in result.stages:
            raise ValueError(f"Duplicate experiment stage {stage.name!r}")
        if stage.reference is not None:
            reference = result.stages.get(stage.reference)
            if reference is None or reference.pixels is None:
                raise ValueError(f"Stage {stage.name!r} requires a completed reference {stage.reference!r}")

    def _beginStage(self, stage: ExperimentStage, setupSeconds: float):
        self._stage = stage
        self.progress = None
        self._frames = 0
        self._gpuSeconds = 0.0
        self.result.stages[stage.name] = StageResult(stage.name, stage.reference, stage.metadata, setupSeconds)

    def _advanceStage(self):
        self._stage = None
        started = perf_counter()
        stage = next(self._stages, None)
        setupSeconds = perf_counter() - started
        if stage is None:
            self._stop(RunStatus.Completed)
            return
        self._validateStage(stage, self.result)
        self._beginStage(stage, setupSeconds)

    def tick(self):
        if not self.running:
            return

        try:
            if self._pending is not None:
                submitId, image = self._pending
                if not self.device.is_submit_finished(submitId):
                    return
                self._pending = None
                self._finishFrame(image)
                if self.progress.finished:
                    self._advanceStage()

            if self._stage is not None:
                self._timing.reset()
                encoder = self.device.create_command_encoder()
                encoder.write_timestamp(self._timing, 0)
                image = self._stage.render(encoder)
                encoder.write_timestamp(self._timing, 1)
                self._pending = (self.device.submit_command_buffer(encoder.finish()), image)
        except (ValueError, RuntimeError, OSError) as error:
            detail = f"{self.activeStage}: {error}" if self.activeStage is not None else str(error)
            self._stop(RunStatus.Failed, detail)

    def _finishFrame(self, image: spy.Texture):
        start, end = self._timing.get_timestamp_results(0, 2)
        self._gpuSeconds += max(0.0, end - start)
        self._frames += 1
        self.progress = self._stage.progress(FrameProgress(self._frames, self._gpuSeconds))
        if self.progress.finished or self.progress.checkpoint:
            self._captureCheckpoint(image, self.progress)

    def _captureCheckpoint(self, image: spy.Texture, progress: StageProgress):
        stage = self._stage
        results = self.result.stages
        pixels = image.to_numpy()
        metrics = {}
        if stage.evaluate is not None:
            reference = results[stage.reference].pixels if stage.reference is not None else None
            metrics = stage.evaluate(pixels, reference)

        result = results[stage.name]
        result.pixels = pixels
        result.checkpoints.append(Checkpoint(self._frames, self._gpuSeconds, progress.work, progress.unit, metrics))
