import math
import sys
import tokenize
import types
import warnings
from collections.abc import Callable
from dataclasses import replace
from pathlib import Path

import numpy as np
import slangpy as spy

from engine.importer.batch import ImportBatch
from engine.importer.formats.assimp import readAssimp
from engine.importer.formats.ply import readPly
from engine.importer.scene import (
    Instance,
    SourceCamera,
    SourceLight,
    SourceScene,
    eulerMatrix,
    transformed,
    unit,
)
from engine.importer.texture import importEnvironment
from engine.scene import StandardMaterial


kFloat16Fields = frozenset(
    (
        "baseColor",
        "specularParams",
        "transmissionColor",
        "indexOfRefraction",
        "specularTransmission",
        "diffuseTransmission",
    )
)
kIgnoredMaterialFields = frozenset(("nestedPriority", "volumeAbsorption"))

_activeBuilder: "SceneBuilder | None" = None


def _materialProperty(name: str):
    def get(self: "Material"):
        surface = self._builder.scene.materials[self._index]
        if name == "name":
            return surface.id
        if name in ("roughness", "metallic"):
            return surface.specularParams[1 if name == "roughness" else 2]
        return getattr(surface, "alphaCutoff" if name == "alphaThreshold" else name)

    def set(self: "Material", value):
        surface = self._builder.scene.materials[self._index]
        if name in kIgnoredMaterialFields:
            warnings.warn(f"{name} is not rendered")
            return
        if name == "name":
            surface.id = value
            return
        if name in ("roughness", "metallic"):
            if not 0 <= value <= 1:
                raise ValueError(f"{name} must be in [0, 1]")
            surface.specularParams[1 if name == "roughness" else 2] = float(np.float16(value))
            return

        updates = {}
        field = name
        if field == "alphaThreshold":
            updates["alphaMode"] = "Mask" if value > 0 else "Opaque"
            field = "alphaCutoff"
        if field in kFloat16Fields:
            value = np.asarray(value, dtype=np.float16).astype(float).tolist()
        updates[field] = value

        updated = surface.updated(**updates)
        for key in updates:
            setattr(surface, key, getattr(updated, key))

    return property(get, set)


class Material:
    __slots__ = ("_builder", "_index")

    def __init__(self, name: str):
        self._builder = _activeBuilder
        self._builder.scene.materials.append(StandardMaterial.default(name))
        self._index = len(self._builder.scene.materials) - 1

    @classmethod
    def _fromIndex(cls, builder: "SceneBuilder", index: int) -> "Material":
        instance = cls.__new__(cls)
        instance._builder = builder
        instance._index = index
        return instance

    name = _materialProperty("name")
    baseColor = _materialProperty("baseColor")
    specularParams = _materialProperty("specularParams")
    emissiveColor = _materialProperty("emissiveColor")
    transmissionColor = _materialProperty("transmissionColor")
    roughness = _materialProperty("roughness")
    metallic = _materialProperty("metallic")
    emissiveFactor = _materialProperty("emissiveFactor")
    indexOfRefraction = _materialProperty("indexOfRefraction")
    specularTransmission = _materialProperty("specularTransmission")
    diffuseTransmission = _materialProperty("diffuseTransmission")
    doubleSided = _materialProperty("doubleSided")
    thinSurface = _materialProperty("thinSurface")
    alphaThreshold = _materialProperty("alphaThreshold")
    nestedPriority = _materialProperty("nestedPriority")
    volumeAbsorption = _materialProperty("volumeAbsorption")


class Camera:
    __slots__ = (
        "name",
        "position",
        "target",
        "up",
        "focalLength",
        "frameHeight",
        "nearPlane",
        "farPlane",
        "apertureRadius",
        "focalDistance",
        "animated",
    )

    def __init__(self, name: str = ""):
        self.name = name
        self.position = spy.float3(0)
        self.target = spy.float3(0, 0, -1)
        self.up = spy.float3(0, 1, 0)
        self.focalLength = 21.0
        self.frameHeight = 24.0
        self.nearPlane = 0.1
        self.farPlane = 1000.0
        self.apertureRadius = 0.0
        self.focalDistance = 1e6
        self.animated = False


class PointLight:
    __slots__ = ("name", "position", "direction", "intensity", "openingAngle", "penumbraAngle")

    def __init__(self, name: str = ""):
        self.name = name
        self.position = spy.float3(0)
        self.direction = spy.float3(0, 0, -1)
        self.intensity = spy.float3(1)
        self.openingAngle = math.pi
        self.penumbraAngle = 0.0


class DirectionalLight(PointLight):
    __slots__ = ()


class TriangleMesh:
    __slots__ = ("_index",)

    @staticmethod
    def createFromFile(filename: str) -> "TriangleMesh":
        mesh = TriangleMesh()
        mesh._index = _activeBuilder._loadMesh(_activeBuilder._resolve(filename))
        return mesh


class Transform:
    __slots__ = ("translation", "rotationEuler", "scaling")

    def __init__(self):
        self.translation = spy.float3(0)
        self.rotationEuler = spy.float3(0)
        self.scaling = spy.float3(1)


kScriptGlobals = {
    "float2": spy.float2,
    "float3": spy.float3,
    "float4": spy.float4,
    "Material": Material,
    "StandardMaterial": Material,
    "Camera": Camera,
    "PointLight": PointLight,
    "DirectionalLight": DirectionalLight,
    "TriangleMesh": TriangleMesh,
    "Transform": Transform,
}


class SceneBuilder:
    def __init__(self, batch: ImportBatch, loadScene: Callable[[ImportBatch, Path], SourceScene]):
        self.batch = batch
        self.loadScene = loadScene
        self.scene = SourceScene()
        self.nodes: list[tuple[str, np.ndarray]] = []
        self._paths: list[Path] = []
        self._cameras: list[Camera] = []
        self._lights: list[PointLight] = []

    def _resolve(self, filename: str) -> Path:
        path = Path(filename)
        return (self._paths[-1].parent / path).resolve() if not path.is_absolute() else path.resolve()

    def _loadMesh(self, path: Path) -> int:
        source = (
            readPly(path)
            if path.suffix.lower() == ".ply"
            else readAssimp(self.batch, path, geometryOnly=True)
        )
        parts = [transformed(part, i.world) for i in source.instances for part in source.meshes[i.mesh]]
        self.scene.meshes.append(parts)
        return len(self.scene.meshes) - 1

    def importScene(self, filename: str):
        path = self._resolve(filename)
        if path.suffix.lower() == ".pyscene":
            _execute(path, self)
            return

        sub = self.loadScene(self.batch, path)
        offset = len(self.scene.meshes)
        self.scene.meshes.extend(sub.meshes)
        self.scene.instances.extend(replace(i, mesh=i.mesh + offset) for i in sub.instances)
        self.scene.materials.extend(sub.materials)
        self.scene.lights.extend(sub.lights)
        self.scene.camera = self.scene.camera or sub.camera
        self.scene.environment = sub.environment or self.scene.environment

    @property
    def materials(self) -> list[Material]:
        return [Material._fromIndex(self, index) for index in range(len(self.scene.materials))]

    def getMaterial(self, name: str) -> Material:
        for index, surface in enumerate(self.scene.materials):
            if surface.id == name:
                return Material._fromIndex(self, index)
        raise ValueError(f"Undefined material {name!r}")

    def addNode(self, name: str, transform: Transform | None = None, parent: int = -1) -> int:
        transform = Transform() if transform is None else transform
        local = np.eye(4)
        local[:3, :3] = eulerMatrix(transform.rotationEuler) @ np.diag(transform.scaling)
        local[:3, 3] = transform.translation
        if parent < -1 or parent >= len(self.nodes):
            raise ValueError(f"Invalid parent node {parent}")
        self.nodes.append((name, local if parent == -1 else self.nodes[parent][1] @ local))
        return len(self.nodes) - 1

    def addTriangleMesh(self, mesh: TriangleMesh, surface: Material) -> int:
        assigned = self.scene.materials[surface._index]
        self.scene.meshes.append([replace(part, material=assigned) for part in self.scene.meshes[mesh._index]])
        return len(self.scene.meshes) - 1

    def addMeshInstance(self, node: int, mesh: int):
        name, world = self.nodes[node]
        self.scene.instances.append(Instance(name, mesh, world))

    def addCamera(self, camera: Camera) -> int:
        self._cameras.append(camera)
        return len(self._cameras) - 1

    def addLight(self, light: PointLight) -> int:
        self._lights.append(light)
        return len(self._lights) - 1

    def loadEnvMap(self, filename: str):
        self.scene.environment = importEnvironment(self.batch, self._resolve(filename))

    def finalize(self):
        if self._cameras:
            cam = self._cameras[0]
            direction = unit(np.asarray(cam.target) - np.asarray(cam.position))
            right = unit(np.cross(direction, cam.up))
            if cam.animated or not np.allclose(right, unit(np.cross(direction, [0, 1, 0])), atol=1e-4):
                raise ValueError("Animated cameras and camera roll are unsupported")
            if cam.focalLength <= 0 or cam.frameHeight <= 0:
                raise ValueError("Invalid camera sensor or focal length")
            fov = np.degrees(2 * np.arctan(cam.frameHeight / (2 * cam.focalLength)))
            self.scene.camera = SourceCamera(
                np.asarray(cam.position),
                direction,
                fov,
                cam.nearPlane,
                cam.farPlane,
                cam.apertureRadius,
                cam.focalDistance,
            )

        for src in self._lights:
            rgb = np.asarray(src.intensity)
            if np.any(rgb < 0) or not 0 <= src.penumbraAngle <= src.openingAngle <= np.pi:
                raise ValueError("Invalid scene light intensity or cone")
            intensity = float(rgb.max())
            self.scene.lights.append(
                SourceLight(
                    src.name,
                    isinstance(src, DirectionalLight),
                    np.asarray(src.position),
                    np.asarray(src.direction),
                    rgb / intensity if intensity else rgb,
                    intensity,
                    src.openingAngle,
                    src.penumbraAngle,
                )
            )


def _execute(path: Path, builder: SceneBuilder):
    global _activeBuilder
    path = path.resolve()
    if path in builder._paths:
        raise ValueError(f"recursive pyscene import: {path}")

    previousBuilder = _activeBuilder
    previousFalcor = sys.modules.get("falcor")
    falcorModule = types.ModuleType("falcor")
    falcorModule.__dict__.update(kScriptGlobals)
    falcorModule.__all__ = list(kScriptGlobals)

    _activeBuilder = builder
    builder._paths.append(path)
    directory = str(path.parent)
    sys.path.insert(0, directory)
    sys.modules["falcor"] = falcorModule
    try:
        namespace = {
            **kScriptGlobals,
            "sceneBuilder": builder,
            "__file__": str(path),
            "__name__": "__pyscene__",
        }
        with tokenize.open(path) as source:
            exec(compile(source.read(), str(path), "exec"), namespace)
    finally:
        if previousFalcor is None:
            sys.modules.pop("falcor", None)
        else:
            sys.modules["falcor"] = previousFalcor
        sys.path.remove(directory)
        builder._paths.pop()
        _activeBuilder = previousBuilder


def readPyscene(
    batch: ImportBatch, path: Path, loadScene: Callable[[ImportBatch, Path], SourceScene]
) -> SourceScene:
    builder = SceneBuilder(batch, loadScene)
    _execute(path, builder)
    builder.finalize()
    return builder.scene
