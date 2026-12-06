from contextlib import ExitStack
from enum import Enum
from time import perf_counter
from typing import Callable, Generator

import numpy as np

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
    """Advance experiment stages and record results from completed renders."""

    def __init__(self):
        self.result: ExperimentResult | None = None
        self.status = RunStatus.Idle
        self.detail = ""
        self.progress: StageProgress | None = None
        self._stages: Generator[ExperimentStage, None, None] | None = None
        self._stage: ExperimentStage | None = None
        self._frames = 0
        self._gpuSeconds = 0.0

    @property
    def running(self) -> bool:
        return self.status is RunStatus.Running

    @property
    def activeStage(self) -> ExperimentStage | None:
        return self._stage

    def start(
        self,
        definition: ExperimentDefinition[SettingsT, PipelineOptionsT],
        context: ExperimentContext,
        pipelineId: str,
        settings: SettingsT,
        options: PipelineOptionsT,
    ) -> str | None:
        """Start a run, returning a reason if the request is rejected."""
        if self.running:
            return "An experiment is already running"

        settingsCopy = settings.model_copy(deep=True)
        optionsCopy = options.model_copy(deep=True)
        if definition.validateStart is not None:
            rejection = definition.validateStart(context, settingsCopy, optionsCopy)
            if rejection is not None:
                return rejection

        result = createExperimentResult(context, pipelineId, definition, settingsCopy)
        stages = definition.stages(context, settingsCopy, optionsCopy)

        with ExitStack() as cleanup:
            cleanup.callback(stages.close)
            started = perf_counter()
            stage = next(stages, None)
            setupSeconds = perf_counter() - started
            if stage is None:
                raise ValueError("The experiment has no stages")
            self._validateStage(stage, result)
            cleanup.pop_all()

        self._stages = stages
        self.result = result
        self.status = RunStatus.Running
        self.detail = ""
        self._beginStage(stage, setupSeconds)
        return None

    def cancel(self, reason: str = ""):
        if self.running:
            self._stop(RunStatus.Cancelled, reason)

    def fail(self, detail: str):
        if self._stage is not None:
            detail = f"{self._stage.name}: {detail}"
        self._stop(RunStatus.Failed, detail)

    def _stop(self, status: RunStatus, detail: str = ""):
        stages = self._stages
        self._stage = None
        self._stages = None
        self.progress = None
        self.status = status
        self.detail = detail

        if stages is not None:
            try:
                stages.close()
            except (ValueError, RuntimeError, OSError) as error:
                self.status = RunStatus.Failed
                cleanupError = f"Closing experiment stages: {error}"
                self.detail = f"{detail}\n{cleanupError}" if detail else cleanupError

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

    def acceptFrame(self, gpuSeconds: float, readPixels: Callable[[], np.ndarray]):
        if self._stage is None:
            raise RuntimeError("No experiment stage is running")

        self._gpuSeconds += gpuSeconds
        self._frames += 1
        self.progress = self._stage.progress(FrameProgress(self._frames, self._gpuSeconds))
        if self.progress.finished or self.progress.checkpoint:
            self._captureCheckpoint(readPixels(), self.progress)
        if self.progress.finished:
            self._advanceStage()

    def _captureCheckpoint(self, pixels: np.ndarray, progress: StageProgress):
        stage = self._stage
        results = self.result.stages
        metrics = {}
        if stage.evaluate is not None:
            reference = results[stage.reference].pixels if stage.reference is not None else None
            metrics = stage.evaluate(pixels, reference)

        result = results[stage.name]
        result.pixels = pixels
        result.checkpoints.append(Checkpoint(self._frames, self._gpuSeconds, progress.work, progress.unit, metrics))
