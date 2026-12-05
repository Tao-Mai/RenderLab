from typing import Literal

from pydantic import Field
import slangpy as spy

from engine.algorithms.shared.pipeline import AlgorithmPipeline, SampleOptions


kGroupSize = 16
kTileSide = 4
kThreadsPerAxis = 8


class PathReuseOptions(SampleOptions):
    maxBounces: int = Field(
        6,
        ge=0,
        le=20,
        title="Max bounces",
        description="Maximum indirect bounces. 0 gives direct illumination only.",
    )
    reusePaths: bool = Field(
        True,
        title="Reuse paths",
        description="Combine 16 paths using balance MIS. Disable for an independent path tracing baseline.",
    )
    grouping: Literal["Tiles", "NRooks"] = Field(
        "NRooks", title="Grouping", json_schema_extra={"labels": {"Tiles": "Tiles", "NRooks": "N-rooks"}}
    )
    shiftGroups: bool = Field(True, title="Shift groups")
    lightSamples: int = Field(
        1,
        ge=1,
        le=16,
        title="Secondary light samples",
        description="Reuse these light samples and their visibility at the second vertex.",
    )


class PathReuse(AlgorithmPipeline):
    configId = "PathReuse"
    displayName = "Path Reuse"
    optionsType = PathReuseOptions
    usesVBuffer = True

    def loadStages(self):
        self.trace = self.stage("trace_paths", scene=True)
        self.reuse = self.stage("reuse_paths", scene=True)

    def allocate(self, pixels: int):
        options = self.options
        self.groupSize = kGroupSize if options.reusePaths and options.maxBounces else 1
        self.local = self.image() if self.groupSize > 1 else self.sample
        self.paths = self.trace.buffer("pathSamples", pixels if self.groupSize > 1 else 1)
        self.lights = self.trace.buffer(
            "lightSamples", pixels * options.lightSamples if self.groupSize > 1 else 1
        )

    def resourceSettings(self) -> tuple:
        options = self.options
        return options.reusePaths and options.maxBounces > 0, options.lightSamples

    def execute(self, encoder: spy.CommandEncoder):
        options = self.options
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
