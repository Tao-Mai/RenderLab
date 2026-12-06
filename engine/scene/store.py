import math
import re
from dataclasses import dataclass
from enum import IntEnum
from pathlib import Path
from typing import ClassVar, Iterator, Literal, TypeVar

import numpy as np
import slangpy as spy
from pydantic import Field

from engine.common import AssetBase, AssetModel, Float3, Float4, readJson, writeJson
from engine.scene.camera import Camera
from engine.scene.material import TextureBinding
from physics import PhysicsDesc


kVertexFloats = 12
kSceneKind = re.compile(r'"kind"\s*:\s*"([^"]+)"')  # position, normal, texcoord, tangent

kBuiltinPixels: dict[str, tuple[str, bool, bytearray]] = {
    "white": ("rgba8_unorm_srgb", False, bytearray([255] * 4)),
    "whiteLinear": ("rgba8_unorm", False, bytearray([255] * 4)),
    "flatNormal": ("rgba8_unorm", False, bytearray([128, 128, 255, 255])),
    "blackCube": ("rgba8_unorm", True, bytearray([0, 0, 0, 255]) * 6),
}

kBuiltinSamplers: dict[str, tuple[str, str]] = {
    "linearRepeat": ("linear", "wrap"),
    "linearClamp": ("linear", "clamp_to_edge"),
    "nearestRepeat": ("point", "wrap"),
    "nearestClamp": ("point", "clamp_to_edge"),
}


def texturePayloadSize(fmt: spy.Format, width: int, height: int, mips: int, layers: int = 1) -> int:
    info = spy.get_format_info(fmt)
    return (
        sum(
            ((max(1, width >> level) + info.block_width - 1) // info.block_width)
            * ((max(1, height >> level) + info.block_height - 1) // info.block_height)
            for level in range(mips)
        )
        * info.bytes_per_block
        * layers
    )


class Transform(AssetModel):
    position: Float3
    rotation: Float4
    scale: Float3
    base: list[list[float]]

    def matrix(self) -> spy.float4x4:
        rotation = spy.math.normalize(spy.quatf(*self.rotation))
        translate = spy.math.matrix_from_translation(self.position)
        rotate = spy.float4x4(spy.math.matrix_from_quat(rotation))
        scale = spy.math.matrix_from_scaling(self.scale)
        # Stored column-major for compatibility with imported basis transforms.
        base = spy.float4x4(np.ascontiguousarray(np.array(self.base, dtype=np.float32).T))
        return translate @ rotate @ scale @ base


class Bounds(AssetModel):
    min: Float3
    max: Float3


class Submesh(AssetModel):
    firstIndex: int
    indexCount: int
    materialId: str


class MeshAsset(AssetBase):
    folder: ClassVar[str] = "Mesh"

    geometry: str
    path: str | None = None
    meshIndex: int | None = None
    importScale: float = 1.0
    bounds: Bounds
    submeshes: list[Submesh]


class TextureAsset(AssetBase):
    folder: ClassVar[str] = "Texture"

    format: str
    cubemap: bool = False
    width: int = Field(gt=0)
    height: int = Field(gt=0)
    mipLevels: int = Field(1, gt=0)
    binary: str | None = None
    path: str | None = None
    chromaticities: dict[str, list[float]] | None = None

    @property
    def spyFormat(self) -> spy.Format:
        return spy.Format[self.format]

    @classmethod
    def builtin(cls, assetId: str) -> "TextureAsset | None":
        entry = kBuiltinPixels.get(assetId)
        if entry is None:
            return None
        fmt, cubemap, _ = entry
        return cls(id=assetId, format=fmt, cubemap=cubemap, width=1, height=1, mipLevels=1)


class SamplerAsset(AssetBase):
    folder: ClassVar[str] = "Sampler"

    minFilter: str = "linear"
    magFilter: str = "linear"
    mipFilter: str = "linear"
    addressU: str = "wrap"
    addressV: str = "wrap"
    addressW: str = "wrap"
    minLod: float = 0.0
    maxLod: float | None = None
    mipLodBias: float = 0.0
    maxAnisotropy: int = 1
    borderColor: tuple[float, float, float, float] = (0.0, 0.0, 0.0, 0.0)

    @classmethod
    def builtin(cls, assetId: str) -> "SamplerAsset | None":
        entry = kBuiltinSamplers.get(assetId)
        if entry is None:
            return None
        filtering, address = entry
        return cls(
            id=assetId,
            minFilter=filtering,
            magFilter=filtering,
            addressU=address,
            addressV=address,
            addressW=address,
        )


class EnvironmentAsset(AssetBase):
    folder: ClassVar[str] = "EnvironmentMap"

    radiance: TextureBinding


class LightType(IntEnum):
    Point = 0
    Directional = 1
    Rectangle = 2


class SceneObject(AssetModel):
    name: str
    meshId: str
    transform: Transform
    physics: PhysicsDesc | None


class SceneLight(AssetModel):
    name: str
    type: Literal["Point", "Directional", "Rectangle"]
    enabled: bool = True
    transform: Transform
    color: Float3
    intensity: float
    openingAngle: float = math.pi
    penumbraAngle: float = 0.0
    areaSize: tuple[float, float] = (1.0, 1.0)

    @property
    def kind(self) -> LightType:
        return LightType[self.type]


class SceneLayerAsset(AssetBase):
    folder: ClassVar[str] = "SceneLayer"

    baseScene: str
    name: str
    objects: list[SceneObject]
    analyticLights: list[SceneLight]


class SceneAsset(AssetBase):
    folder: ClassVar[str] = "Scene"

    kind: Literal["Environment", "ModelPreview"]
    camera: Camera
    cameraCaptures: list[Camera]
    objects: list[SceneObject]
    analyticLights: list[SceneLight]
    environmentMap: str | None = None
    defaultLayer: str | None = None


@dataclass
class MeshGeometry:
    vertices: np.ndarray
    indices: np.ndarray


TAsset = TypeVar("TAsset", bound=AssetBase)


class AssetStore:
    """Cache typed asset models. Binary reads return data owned by the caller."""

    def __init__(self, root: Path):
        self.root = root.resolve(strict=True)
        self._cache: dict[tuple[type[AssetBase], str], AssetBase] = {}

    def get(self, assetType: type[TAsset], assetId: str) -> TAsset:
        key = (assetType, assetId)
        if key not in self._cache:
            asset = assetType.builtin(assetId)
            if asset is None:
                asset = self._read(assetType, assetId)
            self._cache[key] = asset
        return self._cache[key]

    def all(self, assetType: type[TAsset]) -> Iterator[TAsset]:
        directory = self.root / assetType.folder
        if not directory.is_dir():
            return
        for path in directory.glob("*.json"):
            yield self._read(assetType, path.stem)

    def sceneIds(self, kind: str) -> list[str]:
        directory = self.root / SceneAsset.folder
        if not directory.is_dir():
            return []

        result = []
        for path in sorted(directory.glob("*.json")):
            with path.open(encoding="utf-8") as file:
                match = kSceneKind.search(file.read(256))
            if match and match.group(1) == kind:
                result.append(path.stem)
        return result

    def hasBuiltin(self, assetType: type[AssetBase], assetId: str) -> bool:
        return assetType.builtin(assetId) is not None

    def saveCameraCapture(self, sceneId: str, camera: Camera):
        base = self.get(SceneAsset, sceneId)
        updated = base.model_copy(
            update={"camera": camera, "cameraCaptures": [*base.cameraCaptures, camera]}
        )
        writeJson(self.root / SceneAsset.folder / f"{sceneId}.json", updated.model_dump(mode="json"))
        self._cache[SceneAsset, sceneId] = updated

    def _read(self, assetType: type[TAsset], assetId: str) -> TAsset:
        if not assetId or Path(assetId).name != assetId:
            raise ValueError(f"Invalid {assetType.folder} ID: {assetId!r}")

        path = self.root / assetType.folder / f"{assetId}.json"
        asset = assetType.model_validate(readJson(path))
        if asset.id != assetId:
            raise ValueError(f"Asset ID does not match filename: {path}")
        return asset

    def _resolveBinary(self, relativePath: str) -> Path:
        path = (self.root / relativePath).resolve()
        if Path(relativePath).is_absolute() or not path.is_relative_to(self.root):
            raise ValueError(f"Expected a path inside the asset directory: {relativePath}")
        return path

    def readGeometry(self, mesh: MeshAsset) -> MeshGeometry:
        path = self._resolveBinary(mesh.geometry)
        with np.load(path) as data:
            vertices = np.ascontiguousarray(data["vertices"], dtype="<f4")
            indices = np.ascontiguousarray(data["indices"], dtype="<u4")

        if vertices.ndim != 2 or vertices.shape[1] != kVertexFloats or indices.ndim != 1:
            raise ValueError(f"Invalid geometry arrays: {mesh.geometry}")

        vertexCount, indexCount = len(vertices), len(indices)
        for submesh in mesh.submeshes:
            first, count = submesh.firstIndex, submesh.indexCount
            if first < 0 or count <= 0 or count % 3 or first + count > indexCount:
                raise ValueError(f"Invalid submesh range in {mesh.geometry}: {first}, {count}")

        if indexCount and int(indices.max()) >= vertexCount:
            raise ValueError(f"Vertex index outside the vertex buffer in {mesh.geometry}")

        return MeshGeometry(vertices, indices)

    def readTexture(self, texture: TextureAsset) -> memoryview:
        if texture.binary is None:
            return memoryview(kBuiltinPixels[texture.id][2])

        path = self._resolveBinary(texture.binary)
        data = bytearray(path.stat().st_size)
        with path.open("rb") as file:
            file.readinto(data)

        layers = 6 if texture.cubemap else 1
        if texture.mipLevels > max(texture.width, texture.height).bit_length():
            raise ValueError(f"Invalid texture mip count: {texture.id}")

        expected = texturePayloadSize(
            texture.spyFormat, texture.width, texture.height, texture.mipLevels, layers
        )
        if len(data) != expected:
            raise ValueError(
                f"Invalid texture binary size for {texture.binary}: got {len(data)}, expected {expected}"
            )
        return memoryview(data)
