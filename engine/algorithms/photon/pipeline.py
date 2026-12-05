from pydantic import Field
import slangpy as spy

from engine.algorithms.shared.pipeline import AlgorithmPipeline, SampleOptions


class PhotonOptions(SampleOptions):
    maxPathLength: int = Field(
        8,
        ge=2,
        le=20,
        title="Max path length",
        description="Maximum edges from light to camera, including both sides of a photon merge. 2 gives direct lighting.",
    )
    photonsPerFrame: int = Field(
        65536,
        ge=1,
        le=262144,
        title="Photons per frame",
        description="Number of emitted light paths. More photons reduce noise and use more GPU memory.",
    )
    gatherRadius: float = Field(
        0.01,
        ge=0.0001,
        le=1,
        title="Gather radius",
        description="Fraction of the scene bounding sphere radius. Smaller values preserve detail and need more photons.",
        json_schema_extra={"log": True, "format": "%.4f"},
    )


class PhotonMapping(AlgorithmPipeline):
    configId = "PhotonMapping"
    displayName = "Photon Mapping"
    optionsType = PhotonOptions

    def loadStages(self):
        self.emit = self.stage("photon_emit", scene=True, rays=True)
        self.gather = self.stage("photon_gather", scene=True, rays=True)

    def allocate(self, pixels: int):
        options = self.options
        capacity = max(1, options.photonsPerFrame * (options.maxPathLength - 2))
        self.bucketCount = 1 << (capacity - 1).bit_length()
        self.photons = self.emit.buffer("photons", capacity)
        self.heads = self.emit.buffer("hashHeads", self.bucketCount)

    def resourceSettings(self) -> tuple:
        options = self.options
        return options.photonsPerFrame, options.maxPathLength

    def execute(self, encoder: spy.CommandEncoder):
        options = self.options
        uniforms = self.emit.pack(
            "uniforms",
            options,
            sampleIndex=self.frameIndex,
            hashBucketCount=self.bucketCount,
            sceneCenter=self.scene.center,
            sceneRadius=self.scene.radius,
            gatherRadius=self.scene.radius * options.gatherRadius,
        )

        encoder.clear_buffer(self.heads)
        if options.maxPathLength > 2:
            self.emit(
                encoder,
                (options.photonsPerFrame, 1),
                uniforms=uniforms,
                photons=self.photons,
                hashHeads=self.heads,
            )
            encoder.global_barrier()

        self.gather(
            encoder,
            self.extent,
            uniforms=uniforms,
            photons=self.photons,
            hashHeads=self.heads,
            outputImage=self.sample,
        )
