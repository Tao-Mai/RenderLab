from dataclasses import dataclass
from typing import Any, Callable, Generator, Generic, TypeVar

import numpy as np
import slangpy as spy
from pydantic import BaseModel

from engine.scene import AssetStore, Camera, SceneAssets


SettingsT = TypeVar("SettingsT", bound=BaseModel)
PipelineOptionsT = TypeVar("PipelineOptionsT", bound=BaseModel)
ImageEvaluator = Callable[[np.ndarray, np.ndarray | None], dict[str, float | None]]


@dataclass(frozen=True)
class ExperimentContext:
    device: spy.Device
    store: AssetStore
    scene: SceneAssets
    camera: Camera
    width: int
    height: int


@dataclass(frozen=True)
class FrameProgress:
    frames: int
    gpuSeconds: float


@dataclass(frozen=True)
class StageProgress:
    work: int
    unit: str
    finished: bool
    checkpoint: bool = False


@dataclass(frozen=True)
class ExperimentStage:
    name: str
    render: Callable[[spy.CommandEncoder], spy.Texture]
    progress: Callable[[FrameProgress], StageProgress]
    metadata: dict[str, Any]
    reference: str | None = None
    evaluate: ImageEvaluator | None = None


@dataclass(frozen=True)
class ExperimentDefinition(Generic[SettingsT, PipelineOptionsT]):
    name: str
    settingsType: type[SettingsT]
    stages: Callable[[ExperimentContext, SettingsT, PipelineOptionsT], Generator[ExperimentStage, None, None]]
