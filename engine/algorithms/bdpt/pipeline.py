from pydantic import Field
import slangpy as spy

from engine.algorithms.shared.pipeline import AlgorithmPipeline, SampleOptions


class BdptOptions(SampleOptions):
    maxPathLength: int = Field(
        8,
        ge=1,
        le=20,
        title="Max path length",
        description="Maximum edges in the complete light-to-camera path. 1 shows visible emitters; 2 includes direct lighting.",
    )
    lightTracing: bool = Field(
        True,
        title="Light tracing",
        description="Connect light subpaths to the camera. Useful for caustics; included in MIS.",
    )


class Bdpt(AlgorithmPipeline):
    configId = "Bdpt"
    displayName = "BDPT"
    optionsType = BdptOptions

    def loadStages(self):
        self.trace = self.stage("bdpt", scene=True)
        self.resolve = self.stage("resolve")

    def allocate(self, pixels: int):
        self.cameraRadiance = self.image()
        self.splats = self.trace.buffer("splats", 3 * pixels)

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
