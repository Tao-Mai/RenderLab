from typing import Generator

from pydantic import Field

from engine.algorithms.minimal.reference import kDefaultReferenceSpp, kReferenceStage, referenceStage
from engine.algorithms.restir.PT.pipeline import RestirPT, RestirPtOptions
from engine.algorithms.shared.experiments import kMaxExperimentSpp, pipelineStage, timeBudget
from engine.algorithms.shared.pipeline import Options
from engine.experiment import ExperimentContext, ExperimentDefinition, ExperimentStage, evaluateImage


kTimeCheckpoints = 10


class TemporalReuseSettings(Options):
    referenceSpp: int = Field(kDefaultReferenceSpp, ge=1, le=kMaxExperimentSpp, title="Reference spp")
    gpuSeconds: float = Field(
        1.0, ge=0.01, le=60.0, title="GPU seconds per variant", json_schema_extra={"log": True}
    )


def _validateTemporalReuse(
    _context: ExperimentContext, _settings: TemporalReuseSettings, options: RestirPtOptions
) -> str | None:
    if options.indirectOnly or options.maxBounces == 0:
        return "Temporal reuse ablation requires full lighting and at least one indirect bounce"
    return None


def temporalReuseStages(
    context: ExperimentContext, settings: TemporalReuseSettings, options: RestirPtOptions
) -> Generator[ExperimentStage, None, None]:
    base = options.model_copy(update={"accumulate": True})
    yield referenceStage(context, context.scene, base.maxBounces, settings.referenceSpp)

    for enabled, name in ((False, "Temporal reuse off"), (True, "Temporal reuse on")):
        pipeline = RestirPT(context.device, base.model_copy(update={"temporalReuse": enabled}), context.extent)
        pipeline.setScene(context.store, context.scene)
        yield pipelineStage(
            context, name, pipeline, timeBudget(settings.gpuSeconds, kTimeCheckpoints),
            reference=kReferenceStage, evaluate=evaluateImage,
        )
        pipeline = None


kTemporalReuseExperiment = ExperimentDefinition(
    "Temporal reuse ablation", TemporalReuseSettings, temporalReuseStages, validateStart=_validateTemporalReuse
)
