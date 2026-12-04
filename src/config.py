from pathlib import Path

from pydantic import BaseModel, ConfigDict, Field, PrivateAttr, field_validator

from algorithms.registry import GraphConfigs
from common import readJson, writeJson


class EditorConfig(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, validate_assignment=True)

    width: int = Field(gt=0)
    height: int = Field(gt=0)
    title: str
    showSceneObjects: bool
    uiExpanded: dict[str, bool]


class SceneConfig(BaseModel):
    model_config = ConfigDict(extra="forbid")

    initialScene: str = Field(min_length=1)
    layerSelections: dict[str, str]


class RendererConfig(BaseModel):
    model_config = ConfigDict(extra="forbid")

    graph: str
    graphs: GraphConfigs


def mergeConfigEdits(original: dict, edited: dict, disk: dict):
    """Apply locally edited fields to the latest shared configuration."""
    for key in original.keys() - edited.keys():
        disk.pop(key, None)

    for key, value in edited.items():
        if key in original and original[key] == value:
            continue

        previous = original.get(key)
        current = disk.get(key)
        if (
            isinstance(previous, dict)
            and isinstance(value, dict)
            and isinstance(current, dict)
            and current
        ):
            mergeConfigEdits(previous, value, current)
        else:
            disk[key] = value


class ViewerConfig(BaseModel):
    model_config = ConfigDict(extra="forbid")

    assets: str = Field(min_length=1)
    editor: EditorConfig
    scene: SceneConfig
    renderer: RendererConfig

    _path: Path = PrivateAttr()
    _original: dict = PrivateAttr()

    @classmethod
    def load(cls, path: Path) -> "ViewerConfig":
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

        disk = readJson(self._path)
        mergeConfigEdits(self._original, edited, disk)
        self.model_validate(disk)
        writeJson(self._path, disk)
        self._original = edited
