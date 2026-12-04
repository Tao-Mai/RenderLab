from imgui_bundle import imgui
from pydantic import Field
import slangpy as spy

from algorithms.shared.gradient_reconstruction import GradientOptions, GradientReconstruction
from algorithms.shared.pipeline import AlgorithmPipeline, kU32Mask


class GdptOptions(GradientOptions):
    accumulate: bool = True
    maxBounces: int = Field(6, ge=0, le=20)
    samplesPerFrame: int = Field(1, ge=1, le=64)
    roughnessThreshold: float = Field(0.2, ge=0, le=1)


class Gdpt(AlgorithmPipeline):
    configId = "Gdpt"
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

    def drawControls(self):
        options = self.options
        if imgui.collapsing_header("GDPT", imgui.TreeNodeFlags_.default_open):
            _, options.accumulate = imgui.checkbox("Accumulate samples", options.accumulate)
            _, options.maxBounces = imgui.slider_int("Max bounces", options.maxBounces, 0, 20)
            _, options.samplesPerFrame = imgui.slider_int(
                "Samples per frame", options.samplesPerFrame, 1, 64
            )
            _, options.roughnessThreshold = imgui.slider_float(
                "Roughness threshold", options.roughnessThreshold, 0.0, 1.0
            )
            imgui.set_item_tooltip("This threshold classifies rough surfaces for path reconnection.")

        if imgui.collapsing_header("Gradient Reconstruction", imgui.TreeNodeFlags_.default_open):
            GradientReconstruction.drawSettings(options)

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
