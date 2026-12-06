from typing import Any

from engine.algorithms.minimal.pipeline import MinimalPathTracer, PathTracerOptions
from engine.algorithms.shared.experiments import pipelineStage, sampleBudget
from engine.experiment import ExperimentContext, ExperimentStage
from engine.scene import SceneAssets


kReferenceStage = "Path-traced reference"
kReferenceSampleOffset = 1 << 30
kDefaultReferenceSpp = 1024


def referenceStage(
    context: ExperimentContext,
    scene: SceneAssets,
    maxBounces: int,
    targetSpp: int,
    *,
    metadata: dict[str, Any] | None = None,
) -> ExperimentStage:
    pipeline = MinimalPathTracer(
        context.device, PathTracerOptions(accumulate=True, maxBounces=maxBounces), context.extent,
        sampleOffset=kReferenceSampleOffset,
    )
    pipeline.setScene(context.store, scene)
    return pipelineStage(
        context, kReferenceStage, pipeline, sampleBudget(lambda: pipeline.historyLength, targetSpp),
        metadata={"sampleOffset": pipeline.sampleOffset, **(metadata or {})},
    )
