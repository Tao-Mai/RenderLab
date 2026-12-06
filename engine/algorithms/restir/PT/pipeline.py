from typing import TYPE_CHECKING

from pydantic import Field
import slangpy as spy

from engine.algorithms.restir.DI.pipeline import RestirDirectPass
from engine.algorithms.shared.pipeline import AlgorithmPipeline, SampleOptions

if TYPE_CHECKING:
    from engine.experiment import ExperimentDefinition


class RestirPtOptions(SampleOptions):
    maxBounces: int = Field(3, ge=0, le=12, title="Max indirect bounces")
    minRoughness: float = Field(
        0.2, ge=0, le=1, title="Min reconnection roughness", json_schema_extra={"log": True, "format": "%.3f"}
    )
    minDistance: float = Field(
        0.01, ge=0, title="Min reconnection distance", json_schema_extra={"drag": 0.01, "max": 1e6, "format": "%.3f"}
    )
    temporalReuse: bool = Field(True, title="Temporal reuse")
    spatialReuse: bool = Field(True, title="Spatial reuse")
    indirectOnly: bool = Field(False, title="Indirect only")


class RestirPT(AlgorithmPipeline):
    configId = "RestirPT"
    displayName = "ReSTIR PT"
    optionsType = RestirPtOptions
    usesVBuffer = True
    reprojectsHistory = True

    def experiments(self) -> tuple["ExperimentDefinition", ...]:
        from engine.algorithms.restir.PT.experiments import kTemporalReuseExperiment

        return (kTemporalReuseExperiment,)

    def loadStages(self):
        self.direct = RestirDirectPass(self)
        self.local = self.stage("local", scene=True, rays=True)
        self.temporal = self.stage("temporal", scene=True, rays=True)
        self.spatial = self.stage("spatial", scene=True, rays=True)

    def allocate(self, pixels: int):
        self.previousHit = self.image(spy.Format.rgba32_uint)
        self.directColor = self.image()
        self.direct.allocate(pixels)

        self.rng = self.local.buffer("localRngStates", pixels)
        self.candidates = self.local.buffer("temporalReservoirs", pixels)
        self.pathHistory = self.spatial.buffer("history", pixels)

    def execute(self, encoder: spy.CommandEncoder):
        self.direct.execute(
            encoder,
            self.hit,
            self.previousHit,
            self.directColor,
            self.frameIndex,
            self.scene.localLightCount,
        )

        options = self.options
        reconnection = dict(minRoughness=options.minRoughness, minDistance=options.minDistance)

        self.local(
            encoder,
            self.extent,
            vbuffer=self.hit,
            localRngStates=self.rng,
            temporalReservoirs=self.candidates,
            uniforms=dict(
                reconnection=reconnection, sampleIndex=self.frameIndex, maxBounces=options.maxBounces
            ),
        )

        if self.frameIndex and options.temporalReuse and options.maxBounces:
            encoder.global_barrier()
            self.temporal(
                encoder,
                self.extent,
                uniforms=dict(reconnection=reconnection),
                vbuffer=self.hit,
                previousVbuffer=self.previousHit,
                localRngStates=self.rng,
                history=self.pathHistory,
                temporalReservoirs=self.candidates,
            )

        encoder.global_barrier()
        self.spatial(
            encoder,
            self.extent,
            vbuffer=self.hit,
            directColor=self.directColor,
            outputImage=self.sample,
            temporalReservoirs=self.candidates,
            history=self.pathHistory,
            uniforms=dict(
                reconnection=reconnection,
                sampleIndex=self.frameIndex,
                spatialReuse=options.spatialReuse,
                indirectOnly=options.indirectOnly,
            ),
        )
        self.hit, self.previousHit = self.previousHit, self.hit
