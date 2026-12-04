from imgui_bundle import imgui
from pydantic import Field
import slangpy as spy

from algorithms.shared.metropolis import MetropolisOptions, MetropolisPipeline


kCameraDimensions = 2
kDimensionsPerBounce = 9


class PssMltOptions(MetropolisOptions):
    maxBounces: int = Field(8, ge=0, le=20)
    useRussianRoulette: bool = True
    combineLargeSteps: bool = True


class PssMlt(MetropolisPipeline):
    configId = "PSSMLT"
    optionsType = PssMltOptions
    splatChannels = 4

    def primaryDimensions(self) -> int:
        return kCameraDimensions + kDimensionsPerBounce * (self.options.maxBounces + 1)

    def resourceSettings(self) -> tuple:
        options = self.options
        return options.chainCount, options.bootstrapSamples, options.maxBounces

    def drawControls(self):
        if imgui.collapsing_header("PSSMLT", imgui.TreeNodeFlags_.default_open):
            options = self.options
            imgui.text_unformatted(
                f"Accumulated mutation frames: {self.frameIndex if options.accumulate else 1}"
            )
            _, options.accumulate = imgui.checkbox("Accumulate samples", options.accumulate)
            _, options.maxBounces = imgui.slider_int(
                "Max indirect bounces", options.maxBounces, 0, 20
            )
            _, options.useRussianRoulette = imgui.checkbox(
                "Russian roulette", options.useRussianRoulette
            )
            self.drawChainControls()
            _, options.combineLargeSteps = imgui.checkbox(
                "Combine independent large steps", options.combineLargeSteps
            )
            imgui.set_item_tooltip(
                "Balance MIS combines all large-step proposals with the Metropolis estimator, "
                "including rejected proposals."
            )

    def execute(self, encoder: spy.CommandEncoder):
        options = self.options
        uniforms = self.mutate.pack(
            "uniforms", options, frameDim=self.extent, frameIndex=self.frameIndex
        )
        if self.frameIndex == 0:
            self.bootstrapAndInit(encoder, uniforms)

        encoder.clear_buffer(self.splats)
        encoder.clear_buffer(self.batch)
        self.mutate(
            encoder,
            (options.chainCount, 1),
            uniforms=uniforms,
            chains=self.chains,
            primarySamples=self.primary,
            splats=self.splats,
            normalization=self.normalization,
            normalizationBatch=self.batch,
        )
        self.updateNormalization(encoder)

        self.resolve(
            encoder,
            self.extent,
            splats=self.splats,
            color=self.sample,
            sampleDensity=self.sampleDensity,
            params=dict(
                frameDim=self.extent,
                mutationCount=float(options.chainCount * options.mutationsPerFrame),
                sampleWeight=1 / (self.frameIndex + 1) if options.accumulate else 1.0,
            ),
        )
