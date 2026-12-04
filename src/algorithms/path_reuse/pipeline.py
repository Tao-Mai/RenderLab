from imgui_bundle import imgui
import slangpy as spy

from algorithms.settings import PathReuseOptions
from algorithms.shared.pipeline import AlgorithmPipeline


kGroupSize = 16
kTileSide = 4
kThreadsPerAxis = 8
kGroupingValues = ("Tiles", "NRooks")
kGroupingLabels = ["Tiles", "N-rooks"]


class PathReuse(AlgorithmPipeline):
    configId = "PathReuse"
    passSchemas = {"pathReuse": PathReuseOptions}
    shaderDirectory = "path_reuse"
    usesVBuffer = True

    def loadStages(self):
        self.trace = self.stage("trace_paths", scene=True)
        self.reuse = self.stage("reuse_paths", scene=True)

    def allocate(self, pixels: int):
        options = self.settings.passes.pathReuse
        self.groupSize = kGroupSize if options.reusePaths and options.maxBounces else 1
        self.local = self.image() if self.groupSize > 1 else self.sample
        self.paths = self.trace.buffer("pathSamples", pixels if self.groupSize > 1 else 1)
        self.lights = self.trace.buffer(
            "lightSamples", pixels * options.lightSamples if self.groupSize > 1 else 1
        )

    def resourceSettings(self) -> tuple:
        options = self.settings.passes.pathReuse
        return options.reusePaths and options.maxBounces > 0, options.lightSamples

    def drawControls(self):
        if imgui.collapsing_header("Path Reuse", imgui.TreeNodeFlags_.default_open):
            options = self.settings.passes.pathReuse
            _, options.maxBounces = imgui.slider_int("Max bounces", options.maxBounces, 0, 20)
            imgui.set_item_tooltip("Maximum indirect bounces. 0 gives direct illumination only.")
            _, options.reusePaths = imgui.checkbox("Reuse paths", options.reusePaths)
            imgui.set_item_tooltip(
                "Combine 16 paths using balance MIS. "
                "Disable for an independent path tracing baseline."
            )
            _, index = imgui.combo(
                "Grouping", kGroupingValues.index(options.grouping), kGroupingLabels
            )
            options.grouping = kGroupingValues[index]
            _, options.shiftGroups = imgui.checkbox("Shift groups", options.shiftGroups)
            _, options.lightSamples = imgui.slider_int(
                "Secondary light samples", options.lightSamples, 1, 16
            )
            imgui.set_item_tooltip(
                "Reuse these light samples and their visibility at the second vertex."
            )

    def execute(self, encoder: spy.CommandEncoder):
        options = self.settings.passes.pathReuse
        rooks = options.grouping == "NRooks"
        tile = 1 if self.groupSize == 1 else (self.groupSize if rooks else kTileSide)
        offset = self.frameIndex % tile if options.shiftGroups else 0
        uniforms = self.trace.pack(
            "uniforms",
            options,
            sampleIndex=self.frameIndex,
            frameDim=self.extent,
            lightSampleCount=options.lightSamples,
            groupSize=self.groupSize,
            useNRooks=rooks,
            tileOffset=(offset, offset),
        )
        fields = dict(
            uniforms=uniforms,
            vbuffer=self.hit,
            localRadiance=self.local,
            pathSamples=self.paths,
            lightSamples=self.lights,
        )
        self.trace(encoder, self.extent, **fields)

        if self.groupSize > 1:
            groupsX, groupsY = ((length + offset + tile - 1) // tile for length in self.extent)
            threads = (
                groupsX * kThreadsPerAxis,
                groupsY * kThreadsPerAxis,
                self.groupSize if rooks else 1,
            )
            self.reuse(encoder, threads, **fields, outputImage=self.sample)
