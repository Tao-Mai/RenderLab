from pathlib import Path
from typing import Annotated, Any

from pydantic import BaseModel, ConfigDict, Field

from engine.scene import Camera


class ExperimentRequest(BaseModel):
    model_config = ConfigDict(extra="forbid")

    assetRoot: Path
    sceneId: str = Field(min_length=1)
    layerId: str
    camera: Camera
    extent: tuple[Annotated[int, Field(gt=0)], Annotated[int, Field(gt=0)]]
    pipelineId: str
    experiment: str | None = None
    options: dict[str, Any]
    settings: dict[str, Any]
