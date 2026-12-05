from pydantic import Field
import slangpy as spy

from engine.algorithms.shared.gradient_reconstruction import GradientOptions, GradientReconstruction
from engine.algorithms.shared.pipeline import AlgorithmPipeline, kU32Mask


class GdptOptions(GradientOptions):
    accumulate: bool = Field(True, title="Accumulate samples")
    maxBounces: int = Field(6, ge=0, le=20, title="Max bounces")
    samplesPerFrame: int = Field(1, ge=1, le=64, title="Samples per frame")
    roughnessThreshold: float = Field(
        0.2,
        ge=0,
        le=1,
        title="Roughness threshold",
        description="This threshold classifies rough surfaces for path reconnection.",
    )


class Gdpt(AlgorithmPipeline):
    configId = "Gdpt"
    displayName = "GDPT"
    optionsType = GdptOptions

    def loadStages(self):
        self.trace = self.stage("sample", scene=True)
        self.resolve = self.stage("resolve")
        self.solver = GradientReconstruction(self)

    def allocate(self, pixels: int):
        self.paths = self.trace.buffer("pathSamples", pixels)
        self.solver.allocate(self)

    def samplingSettings(self) -> tuple:
        options = self.options
        return options.accumulate, options.maxBounces, options.roughnessThreshold

    def execute(self, encoder: spy.CommandEncoder):
        options = self.options
        if self.frameIndex == 0:
            self.sampleCount = 0
        firstSample = self.sampleCount
        self.sampleCount += options.samplesPerFrame
        self.trace(
            encoder,
            self.extent,
            pathSamples=self.paths,
            params=self.trace.pack(
                "params",
                options,
                frameDim=self.extent,
                sampleIndex=firstSample & kU32Mask,
                sampleCount=options.samplesPerFrame,
            ),
        )

        self.resolve(
            encoder,
            self.extent,
            pathSamples=self.paths,
            **self.solver.inputs,
            params=dict(
                frameDim=self.extent,
                batchScale=1 / options.samplesPerFrame,
                batchWeight=options.samplesPerFrame / self.sampleCount if options.accumulate else 1.0,
            ),
        )
        self.solver.reconstruct(encoder, self.extent, options, self.sample)
