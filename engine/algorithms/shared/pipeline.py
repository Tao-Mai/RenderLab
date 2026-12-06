from contextlib import nullcontext
import inspect
from pathlib import Path
from typing import TYPE_CHECKING, ClassVar

import slangpy as spy
from pydantic import BaseModel, ConfigDict, Field

from engine.common import kShaderIncludes
from engine.gpu import GpuProfiler, GpuScene, RayPass, ToneMapPass
from engine.scene import AssetStore, Camera, SceneAssets

if TYPE_CHECKING:
    from engine.experiment import ExperimentDefinition


kU32Mask = 0xFFFFFFFF
kSharedDir = Path(__file__).parent
kVBufferShader = kSharedDir / "vbuffer.slang"
kAccumulateShader = kSharedDir / "accumulate.slang"
kAlgorithms: dict[str, type["AlgorithmPipeline"]] = {}


class Options(BaseModel):
    model_config = ConfigDict(
        extra="forbid", strict=True, allow_inf_nan=False, validate_assignment=True
    )


class SampleOptions(Options):
    accumulate: bool = Field(True, title="Accumulate")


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
    displayName: ClassVar[str] = ""
    optionsType: ClassVar[type[Options]] = SampleOptions
    usesVBuffer: ClassVar[bool] = False
    reprojectsHistory: ClassVar[bool] = False
    _shaderDir: ClassVar[Path] = kSharedDir

    def __init_subclass__(cls, **kwargs):
        super().__init_subclass__(**kwargs)
        cls._shaderDir = Path(inspect.getfile(cls)).parent
        if cls.configId:
            kAlgorithms[cls.configId] = cls

    def __init__(self, device: spy.Device, options: Options, extent: tuple[int, int]):
        width, height = extent
        if width <= 0 or height <= 0:
            raise ValueError(f"Invalid render extent {extent}")

        self.device = device
        self.options = options
        self.extent = extent
        self.lastSamplingSettings = None
        self.frameIndex = 0
        self.historyLength = 0
        self.history = None
        self.profiler: GpuProfiler | None = None

        self.sample = self.image()
        if self.usesVBuffer:
            self.hit = self.image(spy.Format.rgba32_uint)
            self.motion = self.image(spy.Format.rg32_float)

        self.toneMap = ToneMapPass(device)
        self.accumulator = (
            device.create_compute_kernel(
                device.load_program(str(kAccumulateShader), ["computeMain"])
            )
            if isinstance(options, SampleOptions)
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
        source = name if isinstance(name, Path) else (self._shaderDir / f"{name}.slang")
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
        width, height = self.extent
        # Release the previous geometry and textures before allocating the replacement scene.
        self.scene = None
        self.scene = GpuScene(self.device, self.session, reflection, store, scene, width / height)
        for stage in self.sceneStages:
            if stage.rays:
                stage.rays.vars.gScene = self.scene.parameters
            else:
                stage.sceneParameters = self.scene.parameters

        self._allocateResources(self.resourceSettings())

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

    def _allocateResources(self, settings: tuple):
        width, height = self.extent
        self.allocate(width * height)
        self._allocatedResourceSettings = settings
        self.resetAccumulation()

    def updateResources(self):
        settings = self.resourceSettings()
        if settings != self._allocatedResourceSettings:
            self._allocateResources(settings)

    def samplingSettings(self) -> tuple:
        if isinstance(self.options, SampleOptions):
            return tuple(value for field, value in self.options if field != "accumulate")
        return tuple(self.options)

    def resetAccumulation(self):
        self.frameIndex = 0
        self.historyLength = 0
        self.history = None

    def profile(self, encoder: spy.CommandEncoder, name: str):
        return self.profiler.scope(encoder, name) if self.profiler is not None else nullcontext()

    def resetDefaults(self):
        defaults = self.optionsType()
        for field in self.optionsType.model_fields:
            setattr(self.options, field, getattr(defaults, field))

    def statusLines(self) -> list[str]:
        return []

    def experiments(self) -> tuple["ExperimentDefinition", ...]:
        return ()

    def execute(self, encoder: spy.CommandEncoder):
        raise NotImplementedError

    def render(
        self,
        encoder: spy.CommandEncoder,
        camera: Camera,
        profiler: GpuProfiler | None = None,
    ) -> spy.Texture:
        radiance = self.renderRadiance(encoder, camera, profiler)
        with self.profile(encoder, "tone_map"):
            return self.toneMap(encoder, radiance)

    def renderRadiance(
        self,
        encoder: spy.CommandEncoder,
        camera: Camera,
        profiler: GpuProfiler | None = None,
    ) -> spy.Texture:
        self.profiler = profiler

        sampling = self.samplingSettings()
        if sampling != self.lastSamplingSettings:
            self.frameIndex = self.historyLength = 0
            self.lastSamplingSettings = sampling

        if self.scene.updateCamera(camera):
            self.historyLength = 0
            if not self.reprojectsHistory:
                self.frameIndex = 0

        if self.usesVBuffer:
            self.vbuffer(encoder, self.extent, hitImage=self.hit, gMotionVector=self.motion)
        self.execute(encoder)
        self.frameIndex = (self.frameIndex + 1) & kU32Mask
        self.radiance = self.sample

        if self.accumulator and self.options.accumulate:
            if self.history is None:
                self.history = self.image()
            self.historyLength += 1
            with self.profile(encoder, "accumulate"):
                self.accumulator.dispatch(
                    command_encoder=encoder,
                    thread_count=(*self.extent, 1),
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

        return self.radiance
