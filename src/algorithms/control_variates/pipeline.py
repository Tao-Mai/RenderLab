from typing import Literal

from imgui_bundle import imgui
from pydantic import Field, model_validator
import slangpy as spy

from algorithms.shared.pipeline import AlgorithmPipeline, Options, kU32Mask
from scene import AssetStore, SceneAssets


kReconstructions = ("Weighted", "Uniform", "CrossWeighted", "Primal", "WeightedPoisson")
kModeValues = ("GradientDomain", "ReRendering")
kModeLabels = ["Gradient domain", "Re-rendering"]
kGradientLabels = ["Weighted CV", "Uniform CV", "Cross-weighted CV", "Primal", "Weighted Poisson"]
kRerenderLabels = ["Weighted CV", "Uniform combination", "Cross-weighted CV", "Primal"]
kControlSeedOffset = 0x80000000
kHalfCount = 2


class ControlOptions(Options):
    accumulate: bool = True
    mode: Literal["GradientDomain", "ReRendering"] = "GradientDomain"
    reconstruction: Literal["Weighted", "Uniform", "CrossWeighted", "Primal", "WeightedPoisson"] = (
        "Weighted"
    )
    maxBounces: int = Field(6, ge=0, le=20)
    samplesPerFrame: int = Field(4, ge=4, le=256, multiple_of=2)
    iterations: int = Field(100, ge=0, le=1024)
    seed: int = Field(1, ge=0, le=0xFFFFFFFF)
    controlSamples: int = Field(256, ge=4, le=1048576, multiple_of=2)
    varianceEpsilon: float = Field(0.01, gt=0)
    poissonAlpha: float = Field(0.2, gt=0)
    prefilter: bool = True

    @model_validator(mode="after")
    def checkReconstruction(self):
        if self.mode == "ReRendering" and self.reconstruction == "WeightedPoisson":
            raise ValueError("WeightedPoisson requires GradientDomain")
        return self


class ControlVariates(AlgorithmPipeline):
    configId = "ImageSpaceControlVariates"
    optionsType = ControlOptions

    def __init__(self, device: spy.Device, options: ControlOptions):
        super().__init__(device, options)
        self.sampleCount = 0
        self.controlCount = 0
        self.edited = False
        self.surfaceMaterials = {}
        self.materialId = ""
        self.pendingMaterial = None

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

    def drawControls(self):
        options = self.options
        if not imgui.collapsing_header(
            "Image Space Control Variates", imgui.TreeNodeFlags_.default_open
        ):
            return

        _, options.accumulate = imgui.checkbox("Accumulate samples", options.accumulate)
        _, modeIndex = imgui.combo("Application", kModeValues.index(options.mode), kModeLabels)
        newMode = kModeValues[modeIndex]
        if newMode == "ReRendering" and options.reconstruction == "WeightedPoisson":
            options.reconstruction = "Weighted"
        options.mode = newMode

        if options.mode == "GradientDomain":
            _, index = imgui.combo(
                "Reconstruction", kReconstructions.index(options.reconstruction), kGradientLabels
            )
            options.reconstruction = kReconstructions[index]
        else:
            _, index = imgui.combo(
                "Reconstruction", kReconstructions.index(options.reconstruction), kRerenderLabels
            )
            options.reconstruction = kReconstructions[index]
        imgui.set_item_tooltip(
            "Cross-weighting uses independent half-buffer statistics. "
            "Linear HDR values remain unclamped."
        )
        _, options.maxBounces = imgui.slider_int("Max bounces", options.maxBounces, 0, 20)
        _, samplePairs = imgui.slider_int(
            "Sample pairs per frame", options.samplesPerFrame // kHalfCount, 2, 128
        )
        options.samplesPerFrame = samplePairs * kHalfCount

        if options.mode == "GradientDomain":
            _, options.iterations = imgui.slider_int(
                "Reconstruction iterations", options.iterations, 0, 1024
            )
            _, options.varianceEpsilon = imgui.slider_float(
                "Variance decay epsilon", options.varianceEpsilon, 0.001, 0.1
            )
            if options.reconstruction == "WeightedPoisson":
                _, options.poissonAlpha = imgui.slider_float(
                    "Poisson screening", options.poissonAlpha, 0.01, 1.0
                )
            imgui.text_unformatted(f"Accumulated samples: {self.sampleCount}")
            return

        _, controlPairs = imgui.slider_int(
            "Control sample pairs", options.controlSamples // kHalfCount, 2, 1048576 // kHalfCount
        )
        options.controlSamples = controlPairs * kHalfCount
        _, options.prefilter = imgui.checkbox("Prefilter variances", options.prefilter)
        imgui.text_unformatted(f"Control samples: {self.controlCount} / {options.controlSamples}")
        imgui.text_unformatted(
            "Re-rendering edited materials"
            if self.edited
            else (
                "Control ready: edit scene materials"
                if self.controlCount >= options.controlSamples
                else "Rendering control image"
            )
        )
        if not self.materialId or self.controlCount < options.controlSamples:
            return

        materials = list(self.surfaceMaterials)
        _, index = imgui.combo("Material", materials.index(self.materialId), materials)
        self.materialId = materials[index]
        material = self.surfaceMaterials[self.materialId]

        imgui.begin_disabled(material.baseColorTexture is not None)
        colorChanged, rgb = imgui.color_edit3("Base color", list(material.baseColor)[:3])
        imgui.end_disabled()

        imgui.begin_disabled(material.specularTexture is not None)
        roughChanged, roughness = imgui.slider_float("Roughness", material.roughness, 0.0, 1.0)
        imgui.end_disabled()

        iorChanged, ior = imgui.input_float("IOR", material.indexOfRefraction, format="%.3f")
        if (colorChanged or roughChanged or iorChanged) and ior >= 1:
            self.editSurface(self.materialId, tuple(rgb), roughness, ior)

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
