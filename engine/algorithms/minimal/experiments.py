from typing import Generator

from pydantic import Field

from engine.algorithms.minimal.pipeline import MinimalPathTracer, PathTracerOptions
from engine.algorithms.minimal.reference import kDefaultReferenceSpp, kReferenceStage, referenceStage
from engine.algorithms.shared.experiments import kMaxExperimentSpp, pipelineStage, sampleBudget
from engine.algorithms.shared.pipeline import Options
from engine.experiment import ExperimentContext, ExperimentDefinition, ExperimentStage, evaluateImage


kCheckpointSpp = 16


class ConvergenceSettings(Options):
    referenceSpp: int = Field(kDefaultReferenceSpp, ge=1, le=kMaxExperimentSpp, title="Reference spp")
    targetSpp: int = Field(64, ge=1, le=kMaxExperimentSpp, title="Target spp")


def convergenceStages(
    context: ExperimentContext, settings: ConvergenceSettings, options: PathTracerOptions
) -> Generator[ExperimentStage, None, None]:
    candidate = options.model_copy(update={"accumulate": True})
    yield referenceStage(context, context.scene, candidate.maxBounces, settings.referenceSpp)

    pipeline = MinimalPathTracer(context.device, candidate, context.extent)
    pipeline.setScene(context.store, context.scene)
    yield pipelineStage(
        context, "Path tracer", pipeline,
        sampleBudget(lambda: pipeline.historyLength, settings.targetSpp, kCheckpointSpp),
        reference=kReferenceStage, evaluate=evaluateImage,
        metadata={"sampleOffset": pipeline.sampleOffset},
    )


kConvergenceExperiment = ExperimentDefinition("Path tracing convergence", ConvergenceSettings, convergenceStages)
