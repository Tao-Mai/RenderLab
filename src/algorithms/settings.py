from typing import Generic, Literal, TypeVar

from pydantic import BaseModel, ConfigDict, Field, JsonValue, create_model, model_validator


kMaxIndirectBounces = 1 << 16


class Options(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, allow_inf_nan=False)


class DisplaySettings(Options):
    hdr: bool = True
    postProcess: Literal["Falcor", "RenderLab"] = "RenderLab"
    bloom: bool = True


class SampleOutputSettings(Options):
    model_config = ConfigDict(extra="forbid", strict=True, allow_inf_nan=False, validate_assignment=True)

    accumulate: bool = True
    display: DisplaySettings = Field(default_factory=DisplaySettings)


class PathTracerOptions(Options):
    maxBounces: int = Field(6, ge=0, le=kMaxIndirectBounces)


class BdptOptions(Options):
    maxPathLength: int = Field(8, ge=1, le=20)
    lightTracing: bool = True


class PhotonOptions(Options):
    maxPathLength: int = Field(8, ge=2, le=20)
    photonsPerFrame: int = Field(65536, ge=1, le=262144)
    gatherRadius: float = Field(0.01, ge=0.0001, le=1)


class PathReuseOptions(Options):
    maxBounces: int = Field(6, ge=0, le=20)
    lightSamples: int = Field(1, ge=1, le=16)
    grouping: Literal["Tiles", "NRooks"] = "NRooks"
    reusePaths: bool = True
    shiftGroups: bool = True


class RestirPtOptions(Options):
    maxBounces: int = Field(3, ge=0, le=12)
    minRoughness: float = Field(0.2, ge=0, le=1)
    minDistance: float = Field(0.01, ge=0)
    temporalReuse: bool = True
    spatialReuse: bool = True
    indirectOnly: bool = False


class GradientOptions(Options):
    alpha: float = Field(0.2, ge=0.01, le=4)
    reconstruction: Literal["Primal", "L1", "L2"] = "L1"
    solverIterations: int = Field(32, ge=1, le=1024)
    irlsIterations: int = Field(3, ge=1, le=16)
    irlsEpsilon: float = Field(0.001, gt=0)


class GdptOptions(Options):
    accumulate: bool = True
    maxBounces: int = Field(6, ge=0, le=20)
    samplesPerFrame: int = Field(1, ge=1, le=64)
    roughnessThreshold: float = Field(0.2, ge=0, le=1)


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


class PssMltOptions(MetropolisOptions):
    maxBounces: int = Field(8, ge=0, le=20)
    useRussianRoulette: bool = True
    combineLargeSteps: bool = True


class GdMltOptions(MetropolisOptions, GradientOptions):
    maxPathLength: int = Field(8, ge=1, le=20)
    separateDirect: bool = True
    maxStep: float = Field(1 / 16, gt=0, le=0.5)
    solverIterations: int = Field(128, ge=1, le=1024)
    irlsIterations: int = Field(4, ge=1, le=16)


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


class Passes(BaseModel):
    # Shared display-pass blocks also live in the project configuration.
    model_config = ConfigDict(extra="allow")
    __pydantic_extra__: dict[str, dict[str, JsonValue]]


PassSettings = TypeVar("PassSettings", bound=Passes)


class SampleGraph(Options, Generic[PassSettings]):
    parameters: SampleOutputSettings
    passes: PassSettings


class DisplayGraph(Options, Generic[PassSettings]):
    parameters: DisplaySettings
    passes: PassSettings


def makeGraphModel(
    name: str, passSchemas: dict[str, type[Options]], *, sampleOutput: bool = True
) -> type[BaseModel]:
    if passSchemas:
        passesType = create_model(
            f"{name}Passes",
            __base__=Passes,
            **{
                field: (optionType, Field(default_factory=optionType))
                for field, optionType in passSchemas.items()
            },
        )
    else:
        passesType = Passes
    return SampleGraph[passesType] if sampleOutput else DisplayGraph[passesType]
