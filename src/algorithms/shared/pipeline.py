from contextlib import nullcontext
from pathlib import Path
from typing import ClassVar

from imgui_bundle import imgui
import slangpy as spy
from pydantic import BaseModel

from algorithms.settings import Options, SampleOutputSettings
from common import kShaderIncludes, kShaderRoot, kSourceRoot
from gpu import GpuProfiler, GpuScene, RayPass, ToneMapPass
from scene import AssetStore, Camera, SceneAssets


kU32Mask = 0xFFFFFFFF
kVBufferShader = kShaderRoot / "passes/vbuffer/vbuffer.slang"
kAlgorithms: dict[str, type["AlgorithmPipeline"]] = {}


def _shaderValue(value: object) -> object:
    if isinstance(value, bool):
        return int(value)
    if isinstance(value, dict):
        return {key: _shaderValue(item) for key, item in value.items()}
    return value


class Stage:
    """One shader dispatch. Structured buffers and uniforms use Slang reflection."""

    def __init__(
        self,
        pipeline: "AlgorithmPipeline",
        device: spy.Device,
        session: spy.SlangSession,
        source: Path,
        rays: bool,
        visibility: bool,
    ):
        self.name = source.stem
        self._pipeline = pipeline
        self.device = device
        self.sceneParameters = None
        self._blockFields: dict[str, tuple[str, ...]] = {}
        self.rays = RayPass(device, session, source, visibilityRays=visibility) if rays else None
        if rays:
            self.program = self.rays.program
        else:
            self.program = session.load_program(str(source), ["computeMain"])
            self.kernel = device.create_compute_kernel(self.program)

    def buffer(self, name: str, count: int) -> spy.Buffer:
        return self.device.create_buffer(
            resource_type_layout=self.program.reflection[name],
            element_count=count,
            usage=spy.BufferUsage.unordered_access
            | spy.BufferUsage.shader_resource
            | spy.BufferUsage.copy_source
            | spy.BufferUsage.copy_destination,
            label=name,
        )

    def pack(self, block: str, *sources: BaseModel | dict, **extra) -> dict:
        fields = self._blockFields.get(block)
        if fields is None:
            fields = tuple(
                field.name for field in self.program.reflection[block].type_layout.element_type_layout.fields
            )
            self._blockFields[block] = fields

        merged: dict[str, object] = {}
        for source in sources:
            merged.update(source.model_dump() if isinstance(source, BaseModel) else source)
        merged.update(extra)
        return {name: _shaderValue(merged[name]) for name in fields}

    def __call__(self, encoder: spy.CommandEncoder, extent: tuple[int, ...], **fields):
        bound = {key: _shaderValue(value) for key, value in fields.items()}
        with self._pipeline.profile(encoder, self.name):
            if self.rays:
                self.rays.vars.write(bound)
                self.rays.dispatch(encoder, extent[0], extent[1])
            else:
                if self.sceneParameters is not None:
                    bound["gScene"] = self.sceneParameters
                threads = (*extent, 1) if len(extent) == 2 else extent
                self.kernel.dispatch(command_encoder=encoder, thread_count=threads, vars=bound)


class AlgorithmPipeline:
    configId: ClassVar[str] = ""
    passSchemas: ClassVar[dict[str, type[Options]]] = {}
    usesSampleOutput: ClassVar[bool] = True
    shaderDirectory: ClassVar[str] = ""
    usesVBuffer: ClassVar[bool] = False
    reprojectsHistory: ClassVar[bool] = False

    def __init_subclass__(cls, **kwargs):
        super().__init_subclass__(**kwargs)
        if cls.configId:
            kAlgorithms[cls.configId] = cls

    def __init__(self, device: spy.Device, settings: BaseModel):
        self.device = device
        self.settings = settings
        self.extent = None
        self.layout = None
        self.lastSamplingSettings = None
        self.frameIndex = 0
        self.historyLength = 0
        self.history = None
        self.profiler: GpuProfiler | None = None
        self.toneMap = ToneMapPass(device)
        self.accumulator = (
            device.create_compute_kernel(
                device.load_program(
                    str(kShaderRoot / "passes/accumulate/accumulate.slang"), ["computeMain"]
                )
            )
            if isinstance(settings.parameters, SampleOutputSettings)
            else None
        )

    def stage(
        self, name: str | Path, *, scene: bool = False, rays: bool = False, visibility: bool = True
    ) -> Stage:
        if scene:
            feature = spy.Feature.ray_tracing if rays else spy.Feature.ray_query
            if not self.device.has_feature(feature):
                raise RuntimeError(
                    f"{type(self).__name__} requires {feature.name} on {self.device.info.adapter_name}"
                )
        source = (
            name
            if isinstance(name, Path)
            else (kSourceRoot / "algorithms" / self.shaderDirectory / (name + ".slang"))
        )
        stage = Stage(self, self.device, self.session, source, rays, visibility)
        if scene:
            self.sceneStages.append(stage)
        return stage

    def setScene(self, store: AssetStore, scene: SceneAssets):
        defines = {
            "SAMPLE_GENERATOR_TYPE": "1",
            "USE_ANALYTIC_LIGHTS": str(int(any(light.enabled for light in scene.lights))),
            "USE_EMISSIVE_LIGHTS": str(int(any(m.isEmissive for m in scene.materials.values()))),
            "HAS_ENV": str(int(scene.environment is not None)),
        }
        self.session = self.device.create_slang_session(
            {
                "include_paths": kShaderIncludes,
                "matrix_layout": spy.SlangMatrixLayout.row_major,
                "defines": defines,
            }
        )
        self.sceneStages = []
        if self.usesVBuffer:
            self.vbuffer = self.stage(kVBufferShader, scene=True, rays=True, visibility=False)
        self.loadStages()

        reflection = self.sceneStages[0].program.reflection.gScene
        # Release the previous geometry and textures before allocating the replacement scene.
        self.scene = None
        self.scene = GpuScene(self.device, self.session, reflection, store, scene)
        for stage in self.sceneStages:
            if stage.rays:
                stage.rays.vars.gScene = self.scene.parameters
            else:
                stage.sceneParameters = self.scene.parameters
        self.extent = None

    def image(self, fmt: spy.Format = spy.Format.rgba32_float) -> spy.Texture:
        return self.device.create_texture(
            format=fmt,
            width=self.extent[0],
            height=self.extent[1],
            usage=spy.TextureUsage.unordered_access
            | spy.TextureUsage.shader_resource
            | spy.TextureUsage.copy_source
            | spy.TextureUsage.copy_destination,
        )

    def loadStages(self):
        raise NotImplementedError

    def allocate(self, pixels: int):
        """Allocate algorithm-specific resources for this resolution and set of options."""

    def resourceSettings(self) -> tuple:
        return ()

    def samplingSettings(self) -> tuple:
        return tuple(
            tuple(getattr(self.settings.passes, name))
            for name in type(self.settings.passes).model_fields
        )

    def resetAccumulation(self):
        self.frameIndex = 0
        self.historyLength = 0
        self.history = None

    def profile(self, encoder: spy.CommandEncoder, name: str):
        return self.profiler.scope(encoder, name) if self.profiler is not None else nullcontext()

    def resetDefaults(self):
        if isinstance(self.settings.parameters, SampleOutputSettings):
            self.settings.parameters.accumulate = SampleOutputSettings().accumulate
        for name, optionType in self.passSchemas.items():
            setattr(self.settings.passes, name, optionType())

    def drawUi(self):
        if isinstance(self.settings.parameters, SampleOutputSettings):
            _, self.settings.parameters.accumulate = imgui.checkbox(
                "Accumulate", self.settings.parameters.accumulate
            )
        self.drawControls()

    def drawControls(self):
        """Render algorithm-specific ImGui controls."""

    def execute(self, encoder: spy.CommandEncoder):
        raise NotImplementedError

    def render(
        self,
        encoder: spy.CommandEncoder,
        width: int,
        height: int,
        camera: Camera,
        profiler: GpuProfiler | None = None,
    ) -> spy.Texture:
        self.profiler = profiler
        extent = (width, height)
        layout = self.resourceSettings()
        if extent != self.extent or layout != self.layout:
            self.extent = extent
            self.layout = layout
            self.frameIndex = self.historyLength = 0
            self.history = None
            self.sample = self.image()
            if self.usesVBuffer:
                self.hit = self.image(spy.Format.rgba32_uint)
                self.motion = self.image(spy.Format.rg32_float)
            self.allocate(width * height)

        sampling = self.samplingSettings()
        if sampling != self.lastSamplingSettings:
            self.frameIndex = self.historyLength = 0
            self.lastSamplingSettings = sampling

        if self.scene.updateCamera(camera, extent):
            self.historyLength = 0
            if not self.reprojectsHistory:
                self.frameIndex = 0

        if self.usesVBuffer:
            self.vbuffer(encoder, extent, hitImage=self.hit, gMotionVector=self.motion)
        self.execute(encoder)
        self.frameIndex = (self.frameIndex + 1) & kU32Mask
        self.radiance = self.sample

        if self.accumulator and self.settings.parameters.accumulate:
            if self.history is None:
                self.history = self.image()
            self.historyLength += 1
            with self.profile(encoder, "accumulate"):
                self.accumulator.dispatch(
                    command_encoder=encoder,
                    thread_count=(width, height, 1),
                    vars=dict(
                        sourceColor=self.sample,
                        accumulatedColor=self.history,
                        sampleWeight=1.0 / self.historyLength,
                    ),
                )
            self.radiance = self.history
        else:
            self.historyLength = 0
            self.history = None

        with self.profile(encoder, "tone_map"):
            return self.toneMap(encoder, self.radiance)
