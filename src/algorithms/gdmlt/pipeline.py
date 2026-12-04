from imgui_bundle import imgui
from pydantic import Field
import slangpy as spy

from algorithms.shared.gradient_reconstruction import GradientOptions, GradientReconstruction
from algorithms.shared.metropolis import MetropolisOptions, MetropolisPipeline


kReconstructionFields = frozenset(
    ("reconstruction", "solverIterations", "irlsIterations", "irlsEpsilon")
)
kPathDimensions = 5
kDimensionsPerVertex = 8


class GdMltOptions(MetropolisOptions, GradientOptions):
    maxPathLength: int = Field(8, ge=1, le=20)
    separateDirect: bool = True
    maxStep: float = Field(1 / 16, gt=0, le=0.5)
    solverIterations: int = Field(128, ge=1, le=1024)
    irlsIterations: int = Field(4, ge=1, le=16)


class GdMlt(MetropolisPipeline):
    configId = "GdMlt"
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

    def drawControls(self):
        options = self.options
        if imgui.collapsing_header("GDMLT", imgui.TreeNodeFlags_.default_open):
            imgui.text_unformatted(
                f"Accumulated mutation frames: {self.frameIndex if options.accumulate else 1}"
            )
            _, options.accumulate = imgui.checkbox("Accumulate samples", options.accumulate)
            _, options.maxPathLength = imgui.slider_int(
                "Max path length", options.maxPathLength, 1, 20
            )
            imgui.set_item_tooltip(
                "Number of edges from the camera to the light, including the camera edge."
            )
            _, options.separateDirect = imgui.checkbox(
                "Separate direct illumination", options.separateDirect
            )
            imgui.set_item_tooltip(
                "Trace primary emission and direct illumination per pixel; "
                "use MLT for indirect paths, as in the paper experiments."
            )
            self.drawChainControls()
            _, options.alpha = imgui.slider_float("Primal weight (alpha)", options.alpha, 0.01, 4.0)
            imgui.set_item_tooltip(
                "Shared by the gradient sampling target and screened Poisson reconstruction."
            )

        if imgui.collapsing_header("Gradient Reconstruction", imgui.TreeNodeFlags_.default_open):
            GradientReconstruction.drawSolverControls(options)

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
