from pathlib import Path
from typing import ClassVar

from imgui_bundle import imgui
from pydantic import Field, model_validator
import slangpy as spy

from algorithms.shared.pipeline import AlgorithmPipeline, Options


kMetropolisOps = Path(__file__).parent / "metropolis_ops.slang"


class MetropolisOptions(Options):
    accumulate: bool = True
    chainCount: int = Field(4096, ge=1, le=65536)
    bootstrapSamples: int = Field(65536, ge=1, le=1048576)
    mutationsPerFrame: int = Field(16, ge=1, le=256)
    seed: int = Field(1, ge=0, le=0xFFFFFFFF)
    largeStepProbability: float = Field(0.3, gt=0, le=1)
    minStep: float = Field(1 / 1024, gt=0)
    maxStep: float = Field(1 / 64, gt=0, le=0.5)

    @model_validator(mode="after")
    def checkStepRange(self):
        if self.minStep > self.maxStep:
            raise ValueError("minStep must be at most maxStep")
        return self


class MetropolisPipeline(AlgorithmPipeline):
    optionsType: ClassVar[type[Options]] = MetropolisOptions
    splatChannels: ClassVar[int] = 0

    def __init__(self, device: spy.Device, options: MetropolisOptions):
        super().__init__(device, options)
        self.ops = spy.Module.load_from_file(device, str(kMetropolisOps))

    def primaryDimensions(self) -> int:
        raise NotImplementedError

    def loadStages(self):
        self.bootstrap = self.stage("bootstrap", scene=True)
        self.initialize = self.stage("initialize", scene=True)
        self.mutate = self.stage("mutate", scene=True)
        self.resolve = self.stage("resolve")

    def allocate(self, pixels: int):
        options = self.options
        self.primary = self.initialize.buffer(
            "primarySamples", options.chainCount * self.primaryDimensions()
        )
        self.chains = self.initialize.buffer("chains", options.chainCount)
        self.cdf = (
            self.bootstrap.buffer("bootstrapCdf", options.bootstrapSamples),
            self.bootstrap.buffer("bootstrapCdf", options.bootstrapSamples),
        )
        self.splats = self.mutate.buffer("splats", self.splatChannels * pixels)
        self.normalization = self.initialize.buffer("normalization", 2)
        self.batch = self.mutate.buffer("normalizationBatch", 2)
        self.sampleDensity = self.image()

    def drawChainControls(self):
        options = self.options
        _, options.chainCount = imgui.slider_int("Chains", options.chainCount, 1, 65536)
        _, options.bootstrapSamples = imgui.slider_int(
            "Bootstrap samples", options.bootstrapSamples, 1, 1048576
        )
        _, options.mutationsPerFrame = imgui.slider_int(
            "Mutations per frame", options.mutationsPerFrame, 1, 256
        )
        _, options.largeStepProbability = imgui.slider_float(
            "Large step probability", options.largeStepProbability, 0.01, 1.0
        )
        _, options.minStep = imgui.slider_float(
            "Minimum mutation step",
            options.minStep,
            0.00001,
            options.maxStep,
            "%.5f",
            imgui.SliderFlags_.logarithmic,
        )
        _, options.maxStep = imgui.slider_float(
            "Maximum mutation step",
            options.maxStep,
            options.minStep,
            0.5,
            "%.5f",
            imgui.SliderFlags_.logarithmic,
        )

    def bootstrapAndInit(self, encoder: spy.CommandEncoder, uniforms: dict):
        options = self.options
        source, destination = self.cdf
        count = options.bootstrapSamples
        self.bootstrap(encoder, (count, 1), uniforms=uniforms, bootstrapCdf=source)

        with self.profile(encoder, "scan"):
            stride = 1
            while stride < count:
                self.ops.scan.append_to(
                    encoder, spy.grid((count,)), count, stride, source, destination
                )
                source, destination = destination, source
                stride *= 2

        self.initialize(
            encoder,
            (options.chainCount, 1),
            uniforms=uniforms,
            bootstrapCdf=source,
            chains=self.chains,
            primarySamples=self.primary,
            normalization=self.normalization,
        )

    def updateNormalization(self, encoder: spy.CommandEncoder):
        with self.profile(encoder, "normalize"):
            self.ops.normalize.append_to(encoder, spy.grid((1,)), self.batch, self.normalization)
