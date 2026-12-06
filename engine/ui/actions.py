from dataclasses import dataclass
from typing import Any

from pydantic import BaseModel

from engine.experiment import ExperimentDefinition


@dataclass(frozen=True)
class StartExperiment:
    definition: ExperimentDefinition[Any, Any]
    settings: BaseModel


@dataclass
class EditorActions:
    """One-shot requests raised by the editor and applied by the engine on the next frame."""

    sceneId: str | None = None
    layerId: str | None = None
    pipelineName: str | None = None
    captureCamera: bool = False
    loadCameraIndex: int | None = None
    resetPipeline: bool = False
    pipelineOptionsChanged: bool = False
    startExperiment: StartExperiment | None = None
    cancelExperiment: bool = False
    saveExperiment: bool = False
