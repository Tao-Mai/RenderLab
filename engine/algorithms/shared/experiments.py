from typing import Any, Callable

from engine.algorithms.shared.pipeline import AlgorithmPipeline
from engine.experiment import (
    ExperimentContext,
    ExperimentStage,
    FrameProgress,
    ImageEvaluator,
    StageProgress,
)


kMaxExperimentSpp = 16384


def pipelineStage(
    context: ExperimentContext,
    name: str,
    pipeline: AlgorithmPipeline,
    progress: Callable[[FrameProgress], StageProgress],
    *,
    reference: str | None = None,
    evaluate: ImageEvaluator | None = None,
    metadata: dict[str, Any] | None = None,
) -> ExperimentStage:
    return ExperimentStage(
        name=name,
        render=lambda encoder: pipeline.renderRadiance(encoder, context.width, context.height, context.camera),
        progress=progress,
        metadata={"pipeline": pipeline.configId, "options": pipeline.options.model_dump(mode="json"), **(metadata or {})},
        reference=reference,
        evaluate=evaluate,
    )


def sampleBudget(
    count: Callable[[], int], target: int, interval: int | None = None
) -> Callable[[FrameProgress], StageProgress]:
    if target <= 0:
        raise ValueError(f"Sample budget target must be positive, got {target}")
    if interval is not None and interval <= 0:
        raise ValueError(f"Sample checkpoint interval must be positive, got {interval}")

    nextCheckpoint = interval

    def progress(_: FrameProgress) -> StageProgress:
        nonlocal nextCheckpoint
        samples = count()
        checkpoint = nextCheckpoint is not None and samples >= nextCheckpoint
        if checkpoint:
            nextCheckpoint = (samples // interval + 1) * interval
        return StageProgress(samples, "spp", samples >= target, checkpoint)

    return progress


def timeBudget(seconds: float, checkpoints: int) -> Callable[[FrameProgress], StageProgress]:
    if seconds <= 0.0:
        raise ValueError(f"Time budget must be positive, got {seconds}")
    if checkpoints <= 0:
        raise ValueError(f"Time budget checkpoints must be positive, got {checkpoints}")

    interval = seconds / checkpoints
    nextCheckpoint = interval

    def progress(frame: FrameProgress) -> StageProgress:
        nonlocal nextCheckpoint
        checkpoint = frame.gpuSeconds >= nextCheckpoint
        if checkpoint:
            nextCheckpoint = (int(frame.gpuSeconds / interval) + 1) * interval
        return StageProgress(frame.frames, "frames", frame.gpuSeconds >= seconds, checkpoint)

    return progress
