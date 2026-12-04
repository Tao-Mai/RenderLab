from pathlib import Path

from pydantic import BaseModel, ConfigDict, Field, PrivateAttr

from algorithms.registry import PipelineConfigs
from common import readJson, writeJson


class EditorConfig(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, validate_assignment=True)

    width: int = Field(gt=0)
    height: int = Field(gt=0)
    title: str


class SceneConfig(BaseModel):
    model_config = ConfigDict(extra="forbid")

    initialScene: str = Field(min_length=1)
    layerSelections: dict[str, str]


class RendererConfig(BaseModel):
    model_config = ConfigDict(extra="forbid")

    pipeline: str
    pipelines: PipelineConfigs = Field(default_factory=PipelineConfigs)


class EngineConfig(BaseModel):
    model_config = ConfigDict(extra="forbid")

    assets: str = Field(min_length=1)
    editor: EditorConfig
    scene: SceneConfig
    renderer: RendererConfig

    _path: Path = PrivateAttr()
    _original: dict = PrivateAttr()

    @classmethod
    def load(cls, path: Path) -> "EngineConfig":
        config = cls.model_validate(readJson(path))
        config._path = path.resolve()
        config._original = config.model_dump(mode="json")
        return config

    @property
    def assetRoot(self) -> Path:
        return (self._path.parent / self.assets).resolve()

    def save(self):
        edited = self.model_dump(mode="json")
        if edited == self._original:
            return

        writeJson(self._path, edited)
        self._original = edited
