from imgui_bundle import imgui
from pydantic import Field
import slangpy as spy

from algorithms.shared.pipeline import AlgorithmPipeline, SampleOptions


class BdptOptions(SampleOptions):
    maxPathLength: int = Field(8, ge=1, le=20)
    lightTracing: bool = True


class Bdpt(AlgorithmPipeline):
    configId = "Bdpt"
    optionsType = BdptOptions

    def loadStages(self):
        self.trace = self.stage("bdpt", scene=True)
        self.resolve = self.stage("resolve")

    def allocate(self, pixels: int):
        self.cameraRadiance = self.image()
        self.splats = self.trace.buffer("splats", 3 * pixels)

    def drawControls(self):
        if imgui.collapsing_header("BDPT", imgui.TreeNodeFlags_.default_open):
            options = self.options
            _, options.maxPathLength = imgui.slider_int("Max path length", options.maxPathLength, 1, 20)
            imgui.set_item_tooltip(
                "Maximum edges in the complete light-to-camera path. "
                "1 shows visible emitters; 2 includes direct lighting."
            )
            _, options.lightTracing = imgui.checkbox("Light tracing", options.lightTracing)
            imgui.set_item_tooltip(
                "Connect light subpaths to the camera. Useful for caustics; included in MIS."
            )

    def execute(self, encoder: spy.CommandEncoder):
        encoder.clear_buffer(self.splats)
        self.trace(
            encoder,
            self.extent,
            cameraRadiance=self.cameraRadiance,
            splats=self.splats,
            uniforms=self.trace.pack(
                "uniforms",
                self.options,
                sampleIndex=self.frameIndex,
                frameDim=self.extent,
                sceneCenter=self.scene.center,
                sceneRadius=self.scene.radius,
            ),
        )
        self.resolve(
            encoder,
            self.extent,
            cameraRadiance=self.cameraRadiance,
            splats=self.splats,
            outputImage=self.sample,
        )
