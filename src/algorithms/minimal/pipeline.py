from imgui_bundle import imgui
import slangpy as spy

from algorithms.settings import PathTracerOptions
from algorithms.shared.pipeline import AlgorithmPipeline


kMaxBouncesInEditor = 20


class MinimalPathTracer(AlgorithmPipeline):
    configId = "Minimal"
    passSchemas = {"pathTracer": PathTracerOptions}
    shaderDirectory = "minimal"
    usesVBuffer = True

    def loadStages(self):
        self.trace = self.stage("minimal_path_tracer", scene=True, rays=True)

    def drawControls(self):
        if imgui.collapsing_header("Path Tracer", imgui.TreeNodeFlags_.default_open):
            options = self.settings.passes.pathTracer
            _, options.maxBounces = imgui.slider_int(
                "Max bounces", options.maxBounces, 0, kMaxBouncesInEditor
            )
            imgui.set_item_tooltip("Maximum indirect bounces. 0 gives direct illumination only.")

    def execute(self, encoder: spy.CommandEncoder):
        options = self.settings.passes.pathTracer
        self.trace(
            encoder,
            self.extent,
            vbuffer=self.hit,
            outputImage=self.sample,
            uniforms=self.trace.pack("uniforms", options, sampleIndex=self.frameIndex),
        )
