from collections.abc import Sequence
from dataclasses import dataclass, field
from itertools import product
from pathlib import Path

import numpy as np
import slangpy as spy
from mikktspace import gen_default
from engine.importer.batch import ImportBatch
from engine.scene import (
    Bounds,
    Camera,
    MeshAsset,
    SceneAsset,
    SceneLight,
    SceneObject,
    StandardMaterial,
    Submesh,
    Transform,
)


@dataclass
class Primitive:
    vertices: np.ndarray
    indices: np.ndarray
    material: StandardMaterial


@dataclass
class Instance:
    name: str
    mesh: int
    world: np.ndarray


@dataclass
class SourceCamera:
    position: np.ndarray
    direction: np.ndarray
    fov: float
    near: float
    far: float | None
    lens: float = 0.0
    focus: float = 1e6

    def scaled(self, scale: float, sceneFar: float, speed: float) -> Camera:
        if not 0 < self.fov < 180 or self.near <= 0 or (self.far is not None and self.far <= self.near):
            raise ValueError("Invalid camera projection")
        direction = unit(np.asarray(self.direction))
        return Camera(
            position=(np.asarray(self.position) * scale).tolist(),
            yaw=np.degrees(np.arctan2(direction[2], direction[0])),
            pitch=np.degrees(np.arcsin(direction[1])),
            fieldOfView=self.fov,
            nearPlane=self.near * scale,
            farPlane=self.far * scale if self.far is not None else sceneFar,
            lensRadius=self.lens * scale,
            focalDistance=self.focus * scale,
            mouseSensitivity=0.12,
            speed=speed,
            sprintMultiplier=3,
        )


@dataclass
class SourceLight:
    name: str
    directional: bool
    position: np.ndarray
    direction: np.ndarray
    color: list[float]
    intensity: float
    opening: float = np.pi
    penumbra: float = 0.0

    def descriptor(self, scale: float) -> SceneLight:
        if (
            self.intensity < 0
            or np.any(np.asarray(self.color) < 0)
            or not 0 <= self.penumbra <= self.opening <= np.pi
        ):
            raise ValueError(f"Invalid light parameters for {self.name}")
        z = -unit(np.asarray(self.direction))
        up = [0, 1, 0] if abs(z[1]) < 0.99 else [1, 0, 0]
        x = unit(np.cross(up, z))
        matrix = np.eye(4)
        matrix[:3, :3] = np.column_stack([x, np.cross(z, x), z])
        matrix[:3, 3] = np.asarray(self.position) * scale

        return SceneLight(
            name=self.name,
            type="Directional" if self.directional else "Point",
            enabled=True,
            transform=transform(matrix),
            color=tuple(self.color),
            intensity=self.intensity,
            openingAngle=self.opening,
            penumbraAngle=self.penumbra,
            areaSize=(1.0, 1.0),
        )


@dataclass
class SourceScene:
    meshes: list[list[Primitive]] = field(default_factory=list)
    instances: list[Instance] = field(default_factory=list)
    materials: list[StandardMaterial] = field(default_factory=list)
    lights: list[SourceLight] = field(default_factory=list)
    camera: SourceCamera | None = None
    environment: str | None = None


def quatMatrix(quat: Sequence[float]) -> np.ndarray:
    return spy.math.matrix_from_quat(spy.quatf(*quat)).to_numpy()


def matrixQuat(matrix: np.ndarray) -> list[float]:
    q = spy.math.quat_from_matrix(spy.float3x3(np.ascontiguousarray(matrix, dtype=np.float32)))
    return [float(q.x), float(q.y), float(q.z), float(q.w)]


def eulerMatrix(degrees: Sequence[float]) -> np.ndarray:
    rx, ry, rz = np.radians(degrees)
    return (
        spy.math.matrix_from_rotation_z(float(rz))
        @ spy.math.matrix_from_rotation_y(float(ry))
        @ spy.math.matrix_from_rotation_x(float(rx))
    ).to_numpy()[:3, :3]


def axisAngleMatrix(axis: np.ndarray, degrees: float) -> np.ndarray:
    return spy.math.matrix_from_rotation(
        float(np.radians(degrees)), spy.float3(*unit(axis))
    ).to_numpy()[:3, :3]


def unit(vectors: np.ndarray) -> np.ndarray:
    length = np.linalg.norm(vectors, axis=-1, keepdims=True)
    if np.any(length == 0) or not np.isfinite(length).all():
        raise ValueError("Cannot normalize a zero or non-finite vector")
    return vectors / length


def primitive(
    positions: np.ndarray | Sequence,
    indices: np.ndarray | Sequence,
    surface: StandardMaterial,
    normals: np.ndarray | None = None,
    uv: np.ndarray | None = None,
    tangents: np.ndarray | None = None,
) -> Primitive | None:
    positions = np.asarray(positions, dtype=np.float32).reshape(-1, 3)
    faces = np.asarray(indices).reshape(-1, 3)
    if faces.size and (faces.min() < 0 or faces.max() >= len(positions)):
        raise ValueError("Triangle index out of bounds")
    if not np.isfinite(positions).all():
        raise ValueError("Non-finite vertex position")

    edges = positions[faces[:, 1:]] - positions[faces[:, :1]]
    faceNormals = np.cross(edges[:, 0], edges[:, 1])
    keep = np.any(faceNormals != 0, axis=1)
    faces = faces[keep]
    if not len(faces):
        return None

    if normals is None:
        original = faces.ravel()
        positions = positions[original]
        uv = None if uv is None else uv[original]
        tangents = None
        normals = np.repeat(unit(faceNormals[keep]), 3, axis=0)
        faces = np.arange(len(original)).reshape(-1, 3)
    else:
        # Remove unreferenced vertices together with degenerate faces.
        used, inverse = np.unique(faces.ravel(), return_inverse=True)
        positions, normals = positions[used], unit(np.asarray(normals)[used])
        uv = None if uv is None else uv[used]
        tangents = None if tangents is None else tangents[used]
        faces = inverse.reshape(-1, 3)

    if tangents is not None:
        projected = tangents[:, :3] - normals * (tangents[:, :3] * normals).sum(axis=1, keepdims=True)
        length = np.linalg.norm(projected, axis=1)
        if np.all(length > 1e-6) and np.all(np.abs(tangents[:, 3]) == 1):
            tangents = np.column_stack([projected / length[:, None], tangents[:, 3]])
        else:
            tangents = None

    if uv is None:
        uv = np.zeros((len(positions), 2), dtype=np.float32)
        if tangents is None:
            axis = np.zeros_like(normals)
            axis[:, 2] = 1
            axis[np.abs(normals[:, 2]) > 0.999] = [0, 1, 0]
            tangents = np.column_stack([unit(np.cross(axis, normals)), np.ones(len(normals))])
    elif tangents is None:
        # MikkTSpace returns a frame per corner. Preserve splits at mirrored UV seams.
        corners = faces.ravel()
        attributes = [
            np.ascontiguousarray(a[corners], dtype=np.float32).ravel() for a in (positions, normals, uv)
        ]
        frames = gen_default(range(len(corners)), *attributes)
        if frames is None:
            raise ValueError("MikkTSpace could not generate tangents")
        frames = np.frombuffer(frames, np.float32).reshape(-1, 4)
        n = normals[corners]
        tangent = frames[:, :3] - n * (n * frames[:, :3]).sum(axis=1, keepdims=True)
        missing = np.linalg.norm(tangent, axis=1) < 1e-6
        axis = np.eye(3)[np.abs(n[missing]).argmin(axis=1)]
        tangent[missing] = np.cross(axis, n[missing])
        frames = np.column_stack([unit(tangent), frames[:, 3]])
        _, first, faces = np.unique(
            np.column_stack([corners, frames]), axis=0, return_index=True, return_inverse=True
        )
        source = corners[first]
        positions, normals, uv, tangents = positions[source], normals[source], uv[source], frames[first]

    vertices = np.column_stack([positions, normals, uv, tangents]).astype("<f4")
    if not np.isfinite(vertices).all():
        raise ValueError("Non-finite mesh attribute")
    return Primitive(vertices, faces.ravel().astype("<u4"), surface)


def transformed(part: Primitive, matrix: np.ndarray) -> Primitive:
    linear = matrix[:3, :3]
    vertices = part.vertices.copy()
    vertices[:, :3] = vertices[:, :3] @ linear.T + matrix[:3, 3]
    normals = unit(vertices[:, 3:6] @ np.linalg.inv(linear))
    tangent = vertices[:, 8:11] @ linear.T
    vertices[:, 3:6] = normals
    vertices[:, 8:11] = unit(tangent - normals * (tangent * normals).sum(axis=1, keepdims=True))

    indices = part.indices
    if np.linalg.det(linear) < 0:
        vertices[:, 11] *= -1
        indices = indices.reshape(-1, 3)[:, [0, 2, 1]].ravel()
    return Primitive(vertices, indices, part.material)


def transform(matrix: np.ndarray) -> Transform:
    linear = matrix[:3, :3]
    if (
        not np.isfinite(matrix).all()
        or np.linalg.det(linear) == 0
        or not np.allclose(matrix[3], [0, 0, 0, 1])
    ):
        raise ValueError("Invalid node transform")
    scale = np.linalg.norm(linear, axis=0)
    if np.linalg.det(linear) < 0:
        scale *= -1
    rotation = linear / scale
    base = np.eye(4)
    if np.allclose(rotation.T @ rotation, np.eye(3), atol=1e-5):
        quat = matrixQuat(rotation)
    else:
        scale, quat = np.ones(3), [0, 0, 0, 1]
        base[:3, :3] = linear
    return Transform(
        position=tuple(matrix[:3, 3].tolist()),
        rotation=tuple(quat),
        scale=tuple(scale.tolist()),
        base=base.T.tolist(),
    )


def saveMesh(
    batch: ImportBatch,
    path: Path,
    materialIds: dict[int, str],
    parts: list[Primitive],
    meshName: str,
    meshIndex: int | None,
    meshScale: float,
) -> tuple[str, np.ndarray]:
    meshId = batch.nextId(MeshAsset, meshName)
    vertices = np.concatenate([part.vertices for part in parts])
    vertices[:, :3] *= meshScale

    firstVertex = firstIndex = 0
    indices, submeshes = [], []
    for part in parts:
        key = id(part.material)
        if key not in materialIds:
            assetId = batch.nextId(StandardMaterial, path.stem)
            materialIds[key] = batch.save(part.material.model_copy(update={"id": assetId}))
        indices.append(part.indices + firstVertex)
        submeshes.append(
            Submesh(
                firstIndex=firstIndex,
                indexCount=len(part.indices),
                materialId=materialIds[key],
            )
        )
        firstVertex += len(part.vertices)
        firstIndex += len(part.indices)

    binary = Path("binary/geometry") / (meshId + ".npz")
    with batch.output(binary).open("wb") as file:
        np.savez(
            file,
            vertices=vertices.astype("<f4", copy=False),
            indices=np.concatenate(indices).astype("<u4", copy=False),
        )

    low, high = vertices[:, :3].min(axis=0), vertices[:, :3].max(axis=0)
    batch.save(
        MeshAsset(
            id=meshId,
            geometry=binary.as_posix(),
            path=batch.sourcePath(path),
            meshIndex=meshIndex,
            importScale=meshScale,
            submeshes=submeshes,
            bounds=Bounds(min=tuple(low.tolist()), max=tuple(high.tolist())),
        )
    )
    return meshId, np.array(list(product(*zip(low, high))))


def saveScene(
    batch: ImportBatch,
    path: Path,
    scene: SourceScene,
    name: str,
    scale: float,
    sceneKind: str | None,
    longestSide: float | None,
) -> str:
    materialIds: dict[int, str] = {}

    instances = [i for i in scene.instances if scene.meshes[i.mesh]]
    if not instances:
        raise ValueError(f"No triangle mesh instances: {path}")

    if sceneKind is None:
        parts = [transformed(part, i.world) for i in instances for part in scene.meshes[i.mesh]]
        if longestSide is not None:
            positions = np.concatenate([part.vertices[:, :3] for part in parts])
            extent = float(np.ptp(positions, axis=0).max())
            if extent <= 0:
                raise ValueError(f"Mesh has zero extent: {path}")
            scale = longestSide / extent
        return saveMesh(batch, path, materialIds, parts, name, None, scale)[0]

    sceneId = batch.nextId(SceneAsset, name)
    meshes, objects, bounds = {}, [], []
    for instance in instances:
        index = instance.mesh
        if index not in meshes:
            meshes[index] = saveMesh(
                batch,
                path,
                materialIds,
                scene.meshes[index],
                f"{sceneId}_mesh{index}",
                index,
                1.0,
            )
        meshId, corners = meshes[index]
        world = np.diag([scale, scale, scale, 1]) @ instance.world
        objects.append(SceneObject(name=instance.name, meshId=meshId, transform=transform(world), physics=None))
        bounds.append(corners @ world[:3, :3].T + world[:3, 3])

    corners = np.concatenate(bounds)
    low, high = corners.min(axis=0), corners.max(axis=0)
    radius = max(0.01, np.linalg.norm(high - low) / 2)
    distance = radius * 1.05 / np.sin(np.radians(22.5))
    sceneFar = distance + radius * 2
    if scene.camera:
        camera = scene.camera.scaled(scale, sceneFar, radius * 0.2)
    else:
        source = SourceCamera(
            (low + high) / 2 + [0, 0, distance], np.array([0, 0, -1]), 45, radius * 0.001, sceneFar
        )
        camera = source.scaled(1.0, sceneFar, radius * 0.2)

    return batch.save(
        SceneAsset(
            id=sceneId,
            kind=sceneKind,
            camera=camera,
            analyticLights=[light.descriptor(scale) for light in scene.lights],
            cameraCaptures=[],
            objects=objects,
            environmentMap=scene.environment,
        )
    )
