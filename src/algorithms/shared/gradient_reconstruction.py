from pathlib import Path
from typing import Literal

from imgui_bundle import imgui
from pydantic import Field
import slangpy as spy

from algorithms.shared.pipeline import AlgorithmPipeline, Options


kSolverShaders = Path(__file__).with_name("gradient_reconstruction")
kRelaxation = 1.6
kReconstructionValues = ("L2", "L1", "Primal")
kReconstructionLabels = ["L2", "L1 (IRLS)", "Primal"]


class GradientOptions(Options):
    alpha: float = Field(0.2, ge=0.01, le=4)
    reconstruction: Literal["Primal", "L1", "L2"] = "L1"
    solverIterations: int = Field(32, ge=1, le=1024)
    irlsIterations: int = Field(3, ge=1, le=16)
    irlsEpsilon: float = Field(0.001, gt=0)


class GradientReconstruction:
    def __init__(self, pipeline: AlgorithmPipeline):
        self.pipeline = pipeline
        self.device = pipeline.device
        self.initialize = pipeline.stage(kSolverShaders / "poisson_initialize.slang")
        self.weights = pipeline.stage(kSolverShaders / "poisson_weights.slang")
        self.solve = pipeline.stage(kSolverShaders / "poisson_solve.slang")
        self.compose = pipeline.stage(kSolverShaders / "poisson_compose.slang")

    def allocate(self, pipeline: AlgorithmPipeline):
        self.solution = pipeline.image()
        self.inputs = {
            name: pipeline.image() for name in ("primal", "gradientX", "gradientY", "direct")
        }
        self.weightImages = {}

    @staticmethod
    def drawSolverControls(options: GradientOptions):
        _, index = imgui.combo(
            "Reconstruction", kReconstructionValues.index(options.reconstruction), kReconstructionLabels
        )
        options.reconstruction = kReconstructionValues[index]
        imgui.set_item_tooltip(
            "L2 fits squared residuals. L1 reduces gradient outliers. Primal shows the sampled image."
        )
        _, options.solverIterations = imgui.slider_int(
            "Solver iterations", options.solverIterations, 1, 1024
        )
        if options.reconstruction == "L1":
            _, options.irlsIterations = imgui.slider_int(
                "IRLS iterations", options.irlsIterations, 1, 16
            )
            _, options.irlsEpsilon = imgui.slider_float(
                "IRLS epsilon",
                options.irlsEpsilon,
                0.00001,
                0.1,
                "%.5f",
                imgui.SliderFlags_.logarithmic,
            )

    @classmethod
    def drawSettings(cls, options: GradientOptions):
        _, options.alpha = imgui.slider_float("Primal weight (alpha)", options.alpha, 0.01, 4.0)
        cls.drawSolverControls(options)

    def reconstruct(
        self,
        encoder: spy.CommandEncoder,
        extent: tuple[int, int],
        options: GradientOptions,
        color: spy.Texture,
    ):
        with self.pipeline.profile(encoder, "gradient_reconstruction"):
            self._reconstruct(encoder, extent, options, color)

    def _reconstruct(
        self,
        encoder: spy.CommandEncoder,
        extent: tuple[int, int],
        options: GradientOptions,
        color: spy.Texture,
    ):
        self.initialize(
            encoder,
            extent,
            params=dict(frameDim=extent),
            primal=self.inputs["primal"],
            solution=self.solution,
        )

        if options.reconstruction == "Primal":
            self.weightImages.clear()
        else:
            if not self.weightImages:
                self.weightImages = {
                    name: self.device.create_texture(self.solution.desc)
                    for name in ("primalWeights", "horizontalWeights", "verticalWeights")
                }
            system = {name: self.inputs[name] for name in ("primal", "gradientX", "gradientY")}
            system.update(self.weightImages, solution=self.solution)
            robust = options.reconstruction == "L1"
            for _ in range(options.irlsIterations if robust else 1):
                self.weights(
                    encoder,
                    extent,
                    **system,
                    params=dict(
                        frameDim=extent,
                        alpha=options.alpha,
                        robust=robust,
                        epsilon=options.irlsEpsilon,
                    ),
                )
                for _ in range(options.solverIterations):
                    for parity in (0, 1):
                        self.solve(
                            encoder,
                            extent,
                            **system,
                            params=dict(
                                frameDim=extent,
                                alpha=options.alpha,
                                parity=parity,
                                relaxation=kRelaxation,
                            ),
                        )

        self.compose(
            encoder,
            extent,
            params=dict(frameDim=extent),
            solution=self.solution,
            direct=self.inputs["direct"],
            color=color,
        )
