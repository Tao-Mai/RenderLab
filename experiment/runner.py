from pathlib import Path
from time import perf_counter
from typing import Callable

import slangpy as spy

from engine.algorithms.control_variates.pipeline import ControlVariates
from engine.algorithms.minimal.pipeline import MinimalPathTracer
from engine.algorithms.registry import kAlgorithms, pipelineName
from engine.algorithms.restir.PT.pipeline import RestirPT
from engine.common import createDevice
from engine.scene import AssetStore, SceneAssets
from experiment.control_variates import kMaterialEditExperiment
from experiment.definition import ExperimentContext
from experiment.minimal import kConvergenceExperiment
from experiment.request import ExperimentRequest
from experiment.results import saveExperiment
from experiment.restir_pt import kTemporalReuseExperiment
from experiment.session import ExperimentSession, RunStatus


kReportIntervalSeconds = 0.25
kExperiments = {
    MinimalPathTracer.configId: (kConvergenceExperiment,),
    RestirPT.configId: (kTemporalReuseExperiment,),
    ControlVariates.configId: (kMaterialEditExperiment,),
}


def runExperiment(
    request: ExperimentRequest,
    report: Callable[[str], None],
) -> Path:
    pipelineId = pipelineName(request.pipelineId)
    pipelineType = kAlgorithms[pipelineId]
    definitions = {definition.name: definition for definition in kExperiments.get(pipelineId, ())}
    experiment = request.experiment
    if experiment is None and len(definitions) == 1:
        experiment = next(iter(definitions))
    if experiment not in definitions:
        choices = ", ".join(definitions) or "none"
        raise ValueError(f"Choose an experiment for {pipelineId}. Available: {choices}")

    definition = definitions[experiment]
    settings = definition.settingsType.model_validate(request.settings)
    options = pipelineType.optionsType.model_validate(request.options)
    store = AssetStore(request.assetRoot)
    scene = SceneAssets(store, request.sceneId, request.layerId)
    report(f"Preparing {definition.name}")
    device = createDevice()
    try:
        context = ExperimentContext(device, store, scene, request.camera, request.extent)
        session = ExperimentSession()
        rejection = session.start(definition, context, pipelineId, settings, options)
        if rejection is not None:
            raise ValueError(rejection)

        timing = device.create_query_pool(spy.QueryType.timestamp, 2)
        lastStage = None
        lastReport = 0.0
        try:
            while (stage := session.activeStage) is not None:
                now = perf_counter()
                if stage is not lastStage or now - lastReport >= kReportIntervalSeconds:
                    progress = session.progress
                    report(stage.name if progress is None else f"{stage.name} | {progress.work} {progress.unit}")
                    lastStage, lastReport = stage, now

                timing.reset()
                encoder = device.create_command_encoder()
                encoder.write_timestamp(timing, 0)
                image = stage.pipeline.renderRadiance(encoder, stage.camera)
                encoder.write_timestamp(timing, 1)
                submitId = device.submit_command_buffer(encoder.finish())
                device.wait_for_submit(submitId)
                start, end = timing.get_timestamp_results(0, 2)
                session.acceptFrame(max(0.0, end - start), image.to_numpy)
        except (ValueError, RuntimeError, OSError) as error:
            session.fail(str(error))

        if session.status is RunStatus.Failed:
            raise RuntimeError(session.detail)
        assert session.result is not None and session.status is RunStatus.Completed
        report("Saving experiment")
        return saveExperiment(session.result)
    finally:
        device.wait_for_idle()
