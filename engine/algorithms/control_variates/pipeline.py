from typing import TYPE_CHECKING, Literal

from pydantic import Field, model_validator
import slangpy as spy

from engine.algorithms.shared.pipeline import AlgorithmPipeline, Options, kU32Mask
from engine.scene import AssetStore, SceneAssets

if TYPE_CHECKING:
    from engine.experiment import ExperimentDefinition


kReconstructions = ("Weighted", "Uniform", "CrossWeighted", "Primal", "WeightedPoisson")
kControlSeedOffset = 0x80000000


class ControlOptions(Options):
    accumulate: bool = Field(True, title="Accumulate samples")
    mode: Literal["GradientDomain", "ReRendering"] = Field(
        "GradientDomain",
        title="Application",
        json_schema_extra={"labels": {"GradientDomain": "Gradient domain", "ReRendering": "Re-rendering"}},
    )
    reconstruction: Literal["Weighted", "Uniform", "CrossWeighted", "Primal", "WeightedPoisson"] = Field(
        "Weighted",
        title="Reconstruction",
        description="Cross-weighting uses independent half-buffer statistics. Linear HDR values remain unclamped.",
        json_schema_extra={
            "labels": {
                "Weighted": "Weighted CV",
                "Uniform": "Uniform CV",
                "CrossWeighted": "Cross-weighted CV",
                "Primal": "Primal",
                "WeightedPoisson": "Weighted Poisson",
            },
            "exclude_when": {"mode": {"ReRendering": ("WeightedPoisson",)}},
        },
    )
    maxBounces: int = Field(6, ge=0, le=20, title="Max bounces")
    samplesPerFrame: int = Field(4, ge=4, le=256, multiple_of=2, title="Samples per frame")
    iterations: int = Field(
        100, ge=0, le=1024, title="Reconstruction iterations", json_schema_extra={"visible_when": ("mode", "GradientDomain")}
    )
    seed: int = Field(1, ge=0, le=0xFFFFFFFF, json_schema_extra={"hidden": True})
    controlSamples: int = Field(
        256,
        ge=4,
        le=1048576,
        multiple_of=2,
        title="Control samples",
        json_schema_extra={"visible_when": ("mode", "ReRendering")},
    )
    varianceEpsilon: float = Field(
        0.01,
        gt=0,
        le=0.1,
        title="Variance decay epsilon",
        json_schema_extra={"min": 0.001, "visible_when": ("mode", "GradientDomain")},
    )
    poissonAlpha: float = Field(
        0.2,
        gt=0,
        le=1.0,
        title="Poisson screening",
        json_schema_extra={"min": 0.01, "visible_when": (("mode", "GradientDomain"), ("reconstruction", "WeightedPoisson"))},
    )
    prefilter: bool = Field(
        True, title="Prefilter variances", json_schema_extra={"visible_when": ("mode", "ReRendering")}
    )

    @model_validator(mode="after")
    def checkReconstruction(self):
        if self.mode == "ReRendering" and self.reconstruction == "WeightedPoisson":
            raise ValueError("WeightedPoisson requires GradientDomain")
        return self


class ControlVariates(AlgorithmPipeline):
    configId = "ImageSpaceControlVariates"
    displayName = "Image Space Control Variates"
    optionsType = ControlOptions

    def __init__(self, device: spy.Device, options: ControlOptions, extent: tuple[int, int]):
        super().__init__(device, options, extent)
        self.sampleCount = 0
        self.controlCount = 0
        self.edited = False
        self.surfaceMaterials = {}
        self.materialId = ""
        self.pendingMaterial = None

    def experiments(self) -> tuple["ExperimentDefinition", ...]:
        from engine.algorithms.control_variates.experiments import kMaterialEditExperiment

        return (kMaterialEditExperiment,)

    def setScene(self, store: AssetStore, scene: SceneAssets):
        self.reference = None
        super().setScene(store, scene)
        self.surfaceMaterials = dict(scene.materials)
        self.materialId = next(iter(self.surfaceMaterials), "")
        self.pendingMaterial = None

    def loadStages(self):
        self.trace = self.stage("sample", scene=True)
        self.initialize = self.stage("initialize")
        self.iterate = self.stage("iterate")
        self.poisson = self.stage("poisson")
        self.resolve = self.stage("resolve")
        self.rerender = self.stage("rerender")

    def allocate(self, pixels: int):
        self.moments = self.trace.buffer("moments", 2 * pixels)
        self.controlMoments = (
            self.trace.buffer("moments", 2 * pixels)
            if self.options.mode == "ReRendering"
            else None
        )
        self.solution = self.image()
        self.nextSolution = self.image()
        self.variance = self.image()
        self.controlCount = 0

    def resourceSettings(self) -> tuple:
        return (self.options.mode,)

    def samplingSettings(self) -> tuple:
        options = self.options
        return (
            options.mode,
            options.maxBounces,
            options.seed,
            options.accumulate,
            options.controlSamples,
        )

    def statusLines(self) -> list[str]:
        options = self.options
        if options.mode == "GradientDomain":
            return [f"Accumulated samples: {self.sampleCount}"]
        state = (
            "Re-rendering edited materials"
            if self.edited
            else (
                "Control ready: edit scene materials"
                if self.controlCount >= options.controlSamples
                else "Rendering control image"
            )
        )
        return [f"Control samples: {self.controlCount} / {options.controlSamples}", state]

    @property
    def canEditMaterials(self) -> bool:
        return (
            self.options.mode == "ReRendering"
            and bool(self.materialId)
            and self.controlCount >= self.options.controlSamples
        )

    def captureMaterials(self):
        reflection = self.trace.program.reflection.controlMaterials
        self.reference = self.device.create_shader_object(reflection.type_layout.element_type_layout)
        self.scene.materials.bind(spy.ShaderCursor(self.reference), reflection)

    def editSurface(
        self,
        materialId: str,
        rgb: tuple[float, float, float],
        roughness: float,
        indexOfRefraction: float,
    ):
        self.pendingMaterial = self.surfaceMaterials[materialId].withSurfaceParameters(
            rgb, roughness, indexOfRefraction
        )

    def applyEdit(self):
        material = self.pendingMaterial
        self.scene.updateMaterial(material)
        self.surfaceMaterials[material.id] = material
        self.edited = True
        self.sampleCount = self.editFrame = 0
        self.pendingMaterial = None

    def execute(self, encoder: spy.CommandEncoder):
        options = self.options
        if self.frameIndex == 0:
            self.sampleCount = self.controlCount = self.editFrame = 0
            self.edited = False
            self.captureMaterials()

        rerender = options.mode == "ReRendering"
        if rerender and self.pendingMaterial and self.controlCount >= options.controlSamples:
            self.applyEdit()

        capture = rerender and not self.edited
        if capture:
            count = min(options.samplesPerFrame, options.controlSamples - self.controlCount)
            index = self.controlCount
            self.controlCount += count
            mode, seed = 1, options.seed + kControlSeedOffset
        else:
            count = options.samplesPerFrame
            index = self.sampleCount if options.accumulate else 0
            self.sampleCount = index + count
            mode = 2 if rerender else 0
            seed = options.seed + (0 if options.accumulate else self.editFrame * count)
            self.editFrame += 1

        moments = self.controlMoments if capture else self.moments
        if count:
            self.trace(
                encoder,
                self.extent,
                moments=moments,
                controlMaterials=self.reference,
                params=self.trace.pack(
                    "params",
                    options,
                    frameDim=self.extent,
                    sampleIndex=index,
                    sampleCount=count,
                    seed=seed & kU32Mask,
                    mode=mode,
                ),
            )

        self.reconstruct(encoder, options, moments, capture)

    def reconstruct(
        self, encoder: spy.CommandEncoder, options: ControlOptions, moments: spy.Buffer, capture: bool
    ):
        cross = not capture and options.reconstruction == "CrossWeighted"
        method = kReconstructions.index(options.reconstruction)
        for half in range(2 if cross else 1):
            stats = dict(
                frameDim=self.extent,
                sampleCount=self.controlCount if capture else self.sampleCount,
                halfIndex=half,
                crossWeight=cross,
            )
            source, target = self.solution, self.nextSolution
            if self.edited:
                self.rerender(
                    encoder,
                    self.extent,
                    moments=moments,
                    controlMoments=self.controlMoments,
                    outputImage=source,
                    params=dict(
                        stats=stats,
                        controlSampleCount=self.controlCount,
                        reconstruction=method,
                        prefilter=options.prefilter,
                    ),
                )
            else:
                self.initialize(
                    encoder,
                    self.extent,
                    params=stats,
                    moments=moments,
                    outputImage=source,
                    varianceImage=self.variance,
                )
                iterations = 0 if capture or options.reconstruction == "Primal" else options.iterations
                varianceScale = 1.0
                solverName = "poisson" if options.reconstruction == "WeightedPoisson" else "iterate"
                with self.profile(encoder, solverName):
                    for iteration in range(iterations):
                        fields = dict(
                            moments=moments,
                            inputImage=source,
                            outputImage=target,
                            varianceImage=self.variance,
                        )
                        if options.reconstruction == "WeightedPoisson":
                            self.poisson(
                                encoder,
                                self.extent,
                                **fields,
                                params=dict(stats=stats, poissonAlpha=options.poissonAlpha),
                            )
                        else:
                            self.iterate(
                                encoder,
                                self.extent,
                                **fields,
                                params=dict(
                                    stats=stats, reconstruction=method, varianceScale=varianceScale
                                ),
                            )
                        source, target = target, source
                        varianceScale /= 1 + options.varianceEpsilon + 4 * 2.0**-iteration

            self.resolve(
                encoder,
                self.extent,
                inputImage=source,
                resultImage=self.sample,
                params=dict(frameDim=self.extent, halfIndex=half, crossWeight=cross),
            )
