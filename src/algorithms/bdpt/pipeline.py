from imgui_bundle import imgui
import slangpy as spy

from algorithms.settings import BdptOptions
from algorithms.shared.pipeline import AlgorithmPipeline


class Bdpt(AlgorithmPipeline):
    configId = "Bdpt"
    passSchemas = {"bdpt": BdptOptions}
    shaderDirectory = "bdpt"

    def loadStages(self):
        self.trace = self.stage("bdpt", scene=True)
        self.resolve = self.stage("resolve")

    def allocate(self, pixels: int):
        self.cameraRadiance = self.image()
        self.splats = self.trace.buffer("splats", 3 * pixels)

    def drawControls(self):
        if imgui.collapsing_header("BDPT", imgui.TreeNodeFlags_.default_open):
            options = self.settings.passes.bdpt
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
        options = self.settings.passes.bdpt
        encoder.clear_buffer(self.splats)
        self.trace(
            encoder,
            self.extent,
            cameraRadiance=self.cameraRadiance,
            splats=self.splats,
            uniforms=self.trace.pack(
                "uniforms",
                options,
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
