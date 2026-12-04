from imgui_bundle import imgui
from pydantic import Field
import slangpy as spy

from algorithms.shared.pipeline import AlgorithmPipeline, SampleOptions


kMaxIndirectBounces = 1 << 16
kMaxBouncesInEditor = 20


class PathTracerOptions(SampleOptions):
    maxBounces: int = Field(6, ge=0, le=kMaxIndirectBounces)


class MinimalPathTracer(AlgorithmPipeline):
    configId = "Minimal"
    optionsType = PathTracerOptions
    usesVBuffer = True

    def loadStages(self):
        self.trace = self.stage("minimal_path_tracer", scene=True, rays=True)

    def drawControls(self):
        if imgui.collapsing_header("Path Tracer", imgui.TreeNodeFlags_.default_open):
            options = self.options
            _, options.maxBounces = imgui.slider_int(
                "Max bounces", options.maxBounces, 0, kMaxBouncesInEditor
            )
            imgui.set_item_tooltip("Maximum indirect bounces. 0 gives direct illumination only.")

    def execute(self, encoder: spy.CommandEncoder):
        self.trace(
            encoder,
            self.extent,
            vbuffer=self.hit,
            outputImage=self.sample,
            uniforms=self.trace.pack("uniforms", self.options, sampleIndex=self.frameIndex),
        )
