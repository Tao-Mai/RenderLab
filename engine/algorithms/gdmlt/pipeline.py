from pydantic import Field
import slangpy as spy

from engine.algorithms.shared.gradient_reconstruction import GradientOptions, GradientReconstruction
from engine.algorithms.shared.metropolis import MetropolisOptions, MetropolisPipeline


kReconstructionFields = frozenset(
    ("reconstruction", "solverIterations", "irlsIterations", "irlsEpsilon")
)
kPathDimensions = 5
kDimensionsPerVertex = 8


class GdMltOptions(MetropolisOptions, GradientOptions):
    maxPathLength: int = Field(
        8,
        ge=1,
        le=20,
        title="Max path length",
        description="Number of edges from the camera to the light, including the camera edge.",
    )
    separateDirect: bool = Field(
        True,
        title="Separate direct illumination",
        description="Trace primary emission and direct illumination per pixel; use MLT for indirect paths, as in the paper experiments.",
    )
    maxStep: float = Field(
        1 / 16,
        gt=0,
        le=0.5,
        title="Maximum mutation step",
        json_schema_extra={"min_field": "minStep", "log": True, "format": "%.5f"},
    )
    solverIterations: int = Field(
        128, ge=1, le=1024, title="Solver iterations", json_schema_extra={"section": "Gradient Reconstruction"}
    )
    irlsIterations: int = Field(
        4,
        ge=1,
        le=16,
        title="IRLS iterations",
        json_schema_extra={"section": "Gradient Reconstruction", "visible_when": ("reconstruction", "L1")},
    )


class GdMlt(MetropolisPipeline):
    configId = "GdMlt"
    displayName = "GDMLT"
    optionsType = GdMltOptions
    splatChannels = 10

    def primaryDimensions(self) -> int:
        return kPathDimensions + kDimensionsPerVertex * self.options.maxPathLength

    def loadStages(self):
        super().loadStages()
        self.direct = self.stage("direct", scene=True)
        self.solver = GradientReconstruction(self)

    def allocate(self, pixels: int):
        super().allocate(pixels)
        self.solver.allocate(self)

    def resourceSettings(self) -> tuple:
        options = self.options
        return options.chainCount, options.bootstrapSamples, options.maxPathLength

    def samplingSettings(self) -> tuple:
        return tuple(value for field, value in self.options if field not in kReconstructionFields)

    def execute(self, encoder: spy.CommandEncoder):
        options = self.options
        uniforms = self.mutate.pack(
            "uniforms", options, frameDim=self.extent, frameIndex=self.frameIndex
        )
        if self.frameIndex == 0:
            self.bootstrapAndInit(encoder, uniforms)

        if self.frameIndex == 0 or not options.accumulate:
            encoder.clear_buffer(self.splats)
        encoder.clear_buffer(self.batch)

        frames = self.frameIndex + 1 if options.accumulate else 1
        self.direct(
            encoder,
            self.extent,
            direct=self.solver.inputs["direct"],
            uniforms=uniforms,
            directParams=dict(sampleWeight=1.0 / frames),
        )
        self.mutate(
            encoder,
            (options.chainCount, 1),
            uniforms=uniforms,
            chains=self.chains,
            primarySamples=self.primary,
            splats=self.splats,
            normalizationBatch=self.batch,
        )
        self.updateNormalization(encoder)

        self.resolve(
            encoder,
            self.extent,
            splats=self.splats,
            normalization=self.normalization,
            primal=self.solver.inputs["primal"],
            gradientX=self.solver.inputs["gradientX"],
            gradientY=self.solver.inputs["gradientY"],
            sampleDensity=self.sampleDensity,
            params=dict(
                frameDim=self.extent,
                mutationCount=float(options.chainCount * options.mutationsPerFrame * frames),
            ),
        )
        self.solver.reconstruct(encoder, self.extent, options, self.sample)
