from pathlib import Path

import slangpy as spy

from algorithms.shared.pipeline import AlgorithmPipeline


kDiShaders = Path(__file__).parent / "DI"


class RestirDirectPass:
    def __init__(self, pipeline: AlgorithmPipeline):
        self.temporal = pipeline.stage(kDiShaders / "temporal.slang", rays=True, scene=True)
        self.spatial = pipeline.stage(kDiShaders / "spatial.slang", rays=True, scene=True)

    def allocate(self, pixels: int):
        self.previous = self.temporal.buffer("previousReservoirs", pixels)
        self.candidates = self.temporal.buffer("temporalReservoirs", pixels)
        self.history = self.spatial.buffer("reservoirHistory", pixels)

    def execute(
        self,
        encoder: spy.CommandEncoder,
        hit: spy.Texture,
        previousHit: spy.Texture,
        output: spy.Texture,
        frameIndex: int,
        localLightCount: int,
    ):
        extent = (hit.width, hit.height)
        if frameIndex == 0:
            encoder.clear_buffer(self.previous)
            encoder.clear_texture_uint(previousHit)

        self.temporal(
            encoder,
            extent,
            uniforms=dict(sampleSeed=frameIndex, localAnalyticLightCount=localLightCount),
            vbuffer=hit,
            previousVbuffer=previousHit,
            previousReservoirs=self.previous,
            temporalReservoirs=self.candidates,
        )
        encoder.global_barrier()
        self.spatial(
            encoder,
            extent,
            uniforms=dict(sampleSeed=frameIndex),
            vbuffer=hit,
            outputImage=output,
            temporalReservoirs=self.candidates,
            reservoirHistory=self.history,
        )
        self.previous, self.history = self.history, self.previous


class RestirDI(AlgorithmPipeline):
    configId = "Restir"
    usesVBuffer = True
    reprojectsHistory = True

    def loadStages(self):
        self.direct = RestirDirectPass(self)

    def allocate(self, pixels: int):
        self.previousHit = self.image(spy.Format.rgba32_uint)
        self.direct.allocate(pixels)

    def execute(self, encoder: spy.CommandEncoder):
        self.direct.execute(
            encoder,
            self.hit,
            self.previousHit,
            self.sample,
            self.frameIndex,
            self.scene.localLightCount,
        )
        self.hit, self.previousHit = self.previousHit, self.hit
