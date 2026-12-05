import re
import warnings
from dataclasses import dataclass, field, replace
from pathlib import Path

import numpy as np
from engine.importer.batch import ImportBatch
from engine.importer.formats.ply import readPly
from engine.importer.scene import (
    Instance,
    SourceCamera,
    SourceScene,
    axisAngleMatrix,
    primitive,
    transformed,
    unit,
)
from engine.importer.texture import binding, importTexture
from engine.scene import StandardMaterial

kTokens = re.compile(r'"(?:\\.|[^"\\])*"|#[^\n]*|\[|\]|[^\s"\[\]#]+')
kSphereSegments = (32, 16)
kParameterTypes = {
    "reflectance": ("rgb", "texture"),
    "eta": ("float", "rgb"),
    "k": ("rgb",),
    "P": ("point3",),
    "N": ("normal", "normal3"),
    "uv": ("point2",),
    "indices": ("integer",),
    "L": ("rgb",),
    "remaproughness": ("bool",),
}


def directives(path: Path):
    command, arguments, line = None, [], 0
    with path.open(encoding="utf-8-sig") as file:
        for number, content in enumerate(file, 1):
            for token in kTokens.findall(content):
                if token.startswith("#"):
                    break
                if token[0].isupper():
                    if command:
                        yield command, arguments, line
                    command, arguments, line = token, [], number
                else:
                    arguments.append(token)
    if command:
        yield command, arguments, line


def parameters(args: list[str]) -> dict:
    result = {}
    i = 0
    while i < len(args):
        kind, name = args[i].strip('"').split(maxsplit=1)
        if name in kParameterTypes and kind not in kParameterTypes[name]:
            raise ValueError(f"Unsupported parameter type {kind} for {name}")
        if args[i + 1] == "[":
            end = args.index("]", i + 2)
            raw = args[i + 2 : end]
            i = end + 1
        else:
            raw = [args[i + 1]]
            i += 2
        raw = [s.strip('"') for s in raw]
        if kind in ("string", "texture"):
            value = raw[0]
        elif kind == "bool":
            if raw not in (["true"], ["false"]):
                raise ValueError(f"Invalid Boolean {raw}")
            value = raw == ["true"]
        elif kind in (
            "integer",
            "float",
            "rgb",
            "point2",
            "point3",
            "vector3",
            "normal",
            "normal3",
            "spectrum",
        ):
            array = np.array(raw, dtype=int if kind == "integer" else float)
            if kind == "rgb" and array.shape != (3,):
                raise ValueError(f"Expected three RGB components for {name}")
            value = array.item() if len(array) == 1 else array
        else:
            raise ValueError(f"Unsupported PBRT parameter {kind} {name}")
        if name in result:
            raise ValueError(f"Duplicate parameter {name}")
        result[name] = value
    return result


def readMaterial(name: str, kind: str, p: dict, textures: dict) -> StandardMaterial:
    rough = p.get("roughness", 0)
    rough = p.get("uroughness", rough) + p.get("vroughness", rough)
    if rough < 0:
        raise ValueError("Negative PBRT roughness")
    rough = rough ** (0.25 if p.get("remaproughness", True) else 0.5)
    reflectance = p.get("reflectance", [0.5] * 3)
    fields = {}
    if kind in ("diffuse", "coateddiffuse"):
        if isinstance(reflectance, str):
            fields["baseColorTexture"] = textures[reflectance]
            reflectance = [1] * 3
        if kind == "diffuse":
            rough = 1
    elif kind == "conductor":
        if "reflectance" not in p:
            eta, k = p["eta"], p["k"]
            reflectance = ((eta - 1) ** 2 + k**2) / ((eta + 1) ** 2 + k**2)
    elif kind == "dielectric":
        fields.update(
            specularTransmission=1, indexOfRefraction=float(np.float16(np.mean(p.get("eta", 1.5))))
        )
        reflectance = [1] * 3
    else:
        raise ValueError(f"Unsupported PBRT material {kind}")
    return StandardMaterial.default(
        name,
        baseColor=[*np.asarray(reflectance, dtype=np.float16).astype(float), 1],
        specularParams=[0, float(np.float16(rough)), float(kind == "conductor"), 0],
        doubleSided=True,
        **fields,
    )


def sphere(radius: float, surface: StandardMaterial):
    if radius <= 0:
        raise ValueError("Sphere radius must be positive")
    nu, nv = kSphereSegments
    u, v = np.meshgrid(np.linspace(0, 1, nu + 1), np.linspace(0, 1, nv + 1))
    phi, theta = u.ravel() * 2 * np.pi, v.ravel() * np.pi
    n = np.column_stack([np.cos(phi) * np.sin(theta), np.cos(theta), np.sin(phi) * np.sin(theta)])
    y, x = np.indices((nv, nu))
    a = y * (nu + 1) + x
    top = np.stack([a, a + 1, a + nu + 1], axis=-1)[y > 0]
    bottom = np.stack([a + nu + 1, a + 1, a + nu + 2], axis=-1)[y < nv - 1]
    return primitive(
        n * radius, np.concatenate([top, bottom]), surface, n, np.column_stack([u.ravel(), v.ravel()])
    )


@dataclass
class Attributes:
    matrix: np.ndarray = field(default_factory=lambda: np.eye(4))
    surface: StandardMaterial | None = None
    emission: np.ndarray | None = None
    reverse: bool = False


class PbrtImport:
    def __init__(self, batch: ImportBatch):
        self.batch = batch
        self.scene = SourceScene()
        self.state = Attributes()
        self.stack = []
        self.coordinates = {}
        self.textures = {}
        self.materials = {}
        self.media = {""}
        self.inWorld = False

    def read(self, path: Path, parents: tuple[Path, ...] = ()) -> SourceScene:
        if path in parents:
            raise ValueError(f"Recursive PBRT Include: {path}")
        for cmd, args, line in directives(path):
            try:
                if cmd == "Include":
                    self.read((path.parent / args[0].strip('"')).resolve(), (*parents, path))
                else:
                    self.apply(cmd, args, path.parent)
            except (KeyError, IndexError, TypeError, ValueError) as error:
                raise ValueError(f"{path}:{line}: {cmd}: {error}") from error
        if not parents and (self.stack or not self.inWorld):
            raise ValueError(f"Unbalanced PBRT scene: {path}")
        return self.scene

    def apply(self, cmd: str, args: list[str], directory: Path):
        s = self.state
        if cmd in ("Film", "Sampler", "Integrator", "PixelFilter", "Accelerator"):
            return
        if cmd == "WorldBegin":
            if self.inWorld:
                raise ValueError("Duplicate WorldBegin")
            self.inWorld = True
            self.coordinates["world"] = s.matrix = np.eye(4)
        elif cmd == "AttributeBegin":
            self.stack.append(replace(s))
        elif cmd == "AttributeEnd":
            self.state = self.stack.pop()
        elif cmd == "ReverseOrientation":
            s.reverse = not s.reverse
        elif cmd == "Identity":
            s.matrix = np.eye(4)
        elif cmd in ("Transform", "ConcatTransform"):
            m = np.asarray(args[1:-1], dtype=float).reshape(4, 4).T
            s.matrix = m if cmd == "Transform" else s.matrix @ m
        elif cmd in ("Translate", "Rotate", "Scale", "LookAt"):
            values = np.asarray(args, dtype=float)
            m = np.eye(4)
            if cmd == "Translate":
                m[:3, 3] = values
            elif cmd == "Scale":
                m[:3, :3] = np.diag(values)
            elif cmd == "Rotate":
                m[:3, :3] = axisAngleMatrix(values[1:], float(values[0]))
            else:
                eye, target, up = values.reshape(3, 3)
                z = unit(target - eye)
                x = unit(np.cross(up, z))
                m[:3, :3] = np.column_stack([x, np.cross(z, x), z])
                m[:3, 3] = eye
                m = np.linalg.inv(m)
            s.matrix = s.matrix @ m
        elif cmd == "CoordinateSystem":
            self.coordinates[args[0].strip('"')] = s.matrix
        elif cmd == "CoordSysTransform":
            s.matrix = self.coordinates[args[0].strip('"')]
        elif cmd == "Camera":
            if self.inWorld or args[0] != '"perspective"':
                raise ValueError("Expected a perspective camera preceding WorldBegin")
            p = parameters(args[1:])
            world = np.linalg.inv(s.matrix)
            forward = unit(world[:3, 2])
            up = unit(np.cross(unit(np.cross(forward, [0, 1, 0])), forward))
            if not np.allclose(up, unit(world[:3, 1]), atol=1e-4):
                raise ValueError("Camera roll is unsupported")
            self.coordinates["camera"] = world
            self.scene.camera = SourceCamera(
                world[:3, 3],
                world[:3, 2],
                p.get("fov", 90),
                0.1,
                1000,
                p.get("lensradius", 0),
                p.get("focaldistance", 1e6),
            )
        elif not self.inWorld:
            raise ValueError("Expected WorldBegin")
        elif cmd == "Texture":
            name, channel, kind = [v.strip('"') for v in args[:3]]
            p = parameters(args[3:])
            if (channel, kind) != ("spectrum", "imagemap") or p.get("wrap", "repeat") != "repeat":
                raise ValueError("Unsupported PBRT texture")
            if (
                p.get("mapping", "uv") != "uv"
                or p.get("filter", "bilinear") not in ("bilinear", "trilinear")
                or any(
                    p.get(key, default) != default
                    for key, default in (("uscale", 1), ("vscale", 1), ("udelta", 0), ("vdelta", 0))
                )
            ):
                raise ValueError("Unsupported PBRT imagemap sampling parameters")
            self.textures[name] = binding(importTexture(self.batch, directory / p["filename"], "Srgb"))
        elif cmd in ("Material", "MakeNamedMaterial"):
            p = parameters(args[1:])
            name = args[0].strip('"')
            named = cmd == "MakeNamedMaterial"
            obj = readMaterial(name if named else "", p["type"] if named else name, p, self.textures)
            self.scene.materials.append(obj)
            if named:
                self.materials[name] = obj
            else:
                s.surface = obj
        elif cmd == "NamedMaterial":
            s.surface = self.materials[args[0].strip('"')]
        elif cmd == "AreaLightSource":
            if args[0] == '""':
                s.emission = None
                return
            if args[0] != '"diffuse"':
                raise ValueError("Only diffuse area lights are supported")
            s.emission = parameters(args[1:]).get("L", [1] * 3)
        elif cmd == "MakeNamedMedium":
            if parameters(args[1:]).get("type") != "homogeneous":
                raise ValueError("Expected homogeneous medium")
            self.media.add(args[0].strip('"'))
            warnings.warn("Homogeneous medium is not rendered")
        elif cmd == "MediumInterface":
            if any(v.strip('"') not in self.media for v in args):
                raise ValueError("Undefined medium")
        elif cmd == "Shape":
            self.addShape(args[0].strip('"'), parameters(args[1:]), directory)
        else:
            raise ValueError(f"Unsupported PBRT directive {cmd}")

    def addShape(self, kind: str, p: dict, directory: Path):
        s = self.state
        surface = s.surface or StandardMaterial.default(
            "",
            specularParams=[0] * 4,
            doubleSided=True,
            baseColor=[0, 0, 0, 1] if s.emission is not None else [1] * 4,
        )
        if s.emission is not None:
            surface = surface.updated(emissiveColor=list(s.emission))
            self.scene.materials.append(surface)
        name = p.get("filename", kind)
        if kind == "plymesh":
            mesh = readPly(directory / name)
            parts = [transformed(part, i.world) for i in mesh.instances for part in mesh.meshes[i.mesh]]
            for part in parts:
                part.material = surface
        elif kind == "sphere":
            parts = [sphere(p.get("radius", 1), surface)]
        elif kind == "trianglemesh":
            pos, norm = p["P"].reshape(-1, 3), p["N"].reshape(-1, 3)
            uv = p["uv"].reshape(-1, 2) if "uv" in p else None
            indices = [0, 1, 2] if "indices" not in p and len(pos) == 3 else p["indices"]
            if len(norm) != len(pos) or (uv is not None and len(uv) != len(pos)):
                raise ValueError("Position, normal and UV counts differ")
            part = primitive(pos, indices, surface, norm, uv)
            if part is None:
                raise ValueError("Empty trianglemesh")
            parts = [part]
        else:
            raise ValueError(f"Unsupported PBRT shape {kind}")
        if s.reverse:
            for part in parts:
                part.indices = part.indices.reshape(-1, 3)[:, [0, 2, 1]].ravel()
        self.scene.instances.append(Instance(name, len(self.scene.meshes), s.matrix))
        self.scene.meshes.append(parts)
