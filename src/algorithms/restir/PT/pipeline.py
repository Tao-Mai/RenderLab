from imgui_bundle import imgui
from pydantic import Field
import slangpy as spy

from algorithms.restir.DI.pipeline import RestirDirectPass
from algorithms.shared.pipeline import AlgorithmPipeline, SampleOptions


class RestirPtOptions(SampleOptions):
    maxBounces: int = Field(3, ge=0, le=12)
    minRoughness: float = Field(0.2, ge=0, le=1)
    minDistance: float = Field(0.01, ge=0)
    temporalReuse: bool = True
    spatialReuse: bool = True
    indirectOnly: bool = False


class RestirPT(AlgorithmPipeline):
    configId = "RestirPT"
    optionsType = RestirPtOptions
    usesVBuffer = True
    reprojectsHistory = True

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

    def drawControls(self):
        if imgui.collapsing_header("ReSTIR PT", imgui.TreeNodeFlags_.default_open):
            options = self.options
            _, options.maxBounces = imgui.slider_int(
                "Max indirect bounces", options.maxBounces, 0, 12
            )
            _, options.minRoughness = imgui.slider_float(
                "Min reconnection roughness",
                options.minRoughness,
                0.0,
                1.0,
                "%.3f",
                imgui.SliderFlags_.logarithmic,
            )
            _, options.minDistance = imgui.drag_float(
                "Min reconnection distance", options.minDistance, 0.01, 0.0, 1e6, "%.3f"
            )
            _, options.temporalReuse = imgui.checkbox("Temporal reuse", options.temporalReuse)
            _, options.spatialReuse = imgui.checkbox("Spatial reuse", options.spatialReuse)
            _, options.indirectOnly = imgui.checkbox("Indirect only", options.indirectOnly)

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
