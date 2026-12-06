from dataclasses import dataclass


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
    togglePhysics: bool = False
    stepPhysics: bool = False
    resetPhysics: bool = False
