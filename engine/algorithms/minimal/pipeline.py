from typing import TYPE_CHECKING

from pydantic import Field
import slangpy as spy

from engine.algorithms.shared.pipeline import AlgorithmPipeline, SampleOptions, kU32Mask

if TYPE_CHECKING:
    from engine.experiment import ExperimentDefinition


kMaxIndirectBounces = 1 << 16


class PathTracerOptions(SampleOptions):
    maxBounces: int = Field(
        6,
        ge=0,
        le=kMaxIndirectBounces,
        title="Max bounces",
        description="Maximum indirect bounces. 0 gives direct illumination only.",
        json_schema_extra={"max": 20},
    )


class MinimalPathTracer(AlgorithmPipeline):
    configId = "Minimal"
    displayName = "Path Tracer"
    optionsType = PathTracerOptions
    usesVBuffer = True

    def __init__(
        self, device: spy.Device, options: PathTracerOptions, extent: tuple[int, int], *, sampleOffset: int = 0
    ):
        super().__init__(device, options, extent)
        self.sampleOffset = sampleOffset

    def experiments(self) -> tuple["ExperimentDefinition", ...]:
        from engine.algorithms.minimal.experiments import kConvergenceExperiment

        return (kConvergenceExperiment,)

    def loadStages(self):
        self.trace = self.stage("minimal_path_tracer", scene=True, rays=True)

    def execute(self, encoder: spy.CommandEncoder):
        self.trace(
            encoder,
            self.extent,
            vbuffer=self.hit,
            outputImage=self.sample,
            uniforms=self.trace.pack(
                "uniforms", self.options, sampleIndex=(self.frameIndex + self.sampleOffset) & kU32Mask
            ),
        )
