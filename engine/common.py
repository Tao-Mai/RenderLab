import json
from pathlib import Path
from tempfile import NamedTemporaryFile
from typing import Annotated, ClassVar

import slangpy as spy
from pydantic import BaseModel, ConfigDict, PlainSerializer, StrictFloat, ValidateAs


kProjectRoot = Path(__file__).resolve().parents[1]
kEngineRoot = kProjectRoot / "engine"
kShaderRoot = kEngineRoot / "shaders"
kShaderIncludes = [kShaderRoot, kEngineRoot, spy.SHADER_PATH]
kDefaultConfig = kProjectRoot / "config" / "config.json"
kCacheRoot = kProjectRoot / ".cache" / "slangpy"
kShaderCache = kCacheRoot / "shaders"
kModuleCache = kCacheRoot / "modules"


def createDevice() -> spy.Device:
    kShaderCache.mkdir(parents=True, exist_ok=True)
    kModuleCache.mkdir(parents=True, exist_ok=True)
    return spy.Device(
        type=spy.DeviceType.vulkan,
        compiler_options={"include_paths": kShaderIncludes},
        shader_cache_path=kShaderCache,
        module_cache_path=kModuleCache,
    )


class AssetModel(BaseModel):
    model_config = ConfigDict(extra="forbid", allow_inf_nan=False)


class AssetBase(AssetModel):
    folder: ClassVar[str]
    id: str

    @classmethod
    def builtin(cls, assetId: str):
        return None


Float3 = Annotated[
    spy.float3,
    ValidateAs(tuple[StrictFloat, StrictFloat, StrictFloat], spy.float3),
    PlainSerializer(list, return_type=list[float]),
]

Float4 = Annotated[
    spy.float4,
    ValidateAs(tuple[StrictFloat, StrictFloat, StrictFloat, StrictFloat], spy.float4),
    PlainSerializer(list, return_type=list[float]),
]


def readJson(path: Path) -> dict:
    try:
        with path.open(encoding="utf-8-sig") as file:
            return json.load(file)
    except json.JSONDecodeError as error:
        raise ValueError(f"{path}: {error}") from error


def writeJson(path: Path, data: dict):
    file = NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent, delete=False)
    temporary = Path(file.name)

    try:
        with file:
            json.dump(data, file, indent=4, ensure_ascii=False, allow_nan=False)
            file.write("\n")

        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)
