from pathlib import Path
from typing import Literal

from pydantic import Field
import slangpy as spy

from engine.algorithms.shared.pipeline import AlgorithmPipeline, Options


kSolverShaders = Path(__file__).with_name("gradient_reconstruction")
kRelaxation = 1.6


class GradientOptions(Options):
    alpha: float = Field(
        0.2, ge=0.01, le=4, title="Primal weight (alpha)", json_schema_extra={"section": "Gradient Reconstruction"}
    )
    reconstruction: Literal["Primal", "L1", "L2"] = Field(
        "L1",
        title="Reconstruction",
        description="L2 fits squared residuals. L1 reduces gradient outliers. Primal shows the sampled image.",
        json_schema_extra={
            "section": "Gradient Reconstruction",
            "labels": {"Primal": "Primal", "L1": "L1 (IRLS)", "L2": "L2"},
        },
    )
    solverIterations: int = Field(
        32, ge=1, le=1024, title="Solver iterations", json_schema_extra={"section": "Gradient Reconstruction"}
    )
    irlsIterations: int = Field(
        3,
        ge=1,
        le=16,
        title="IRLS iterations",
        json_schema_extra={"section": "Gradient Reconstruction", "visible_when": ("reconstruction", "L1")},
    )
    irlsEpsilon: float = Field(
        0.001,
        gt=0,
        le=0.1,
        title="IRLS epsilon",
        json_schema_extra={
            "section": "Gradient Reconstruction",
            "visible_when": ("reconstruction", "L1"),
            "min": 1e-5,
            "log": True,
            "format": "%.5f",
        },
    )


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
