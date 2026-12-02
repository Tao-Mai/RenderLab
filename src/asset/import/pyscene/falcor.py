"""RenderLab's native Python scene API. Scene operations call the C++ importer."""

import math
from pathlib import Path
import sys
import tokenize

__all__ = ["float2", "float3", "float4", "Material", "StandardMaterial", "Camera",
           "PointLight", "DirectionalLight", "TriangleMesh", "Transform"]

_activeBuilder = None


class _Vector(tuple):
    __slots__ = ()
    kSize = 0

    def __new__(cls, *values):
        if len(values) == 1:
            values = tuple(values[0]) if hasattr(values[0], "__iter__") else values * cls.kSize
        if len(values) != cls.kSize:
            raise ValueError(f"{cls.__name__} requires {cls.kSize} components")
        return tuple.__new__(cls, map(float, values))

    def _apply(self, other, operation):
        values = other if hasattr(other, "__iter__") else (other,) * self.kSize
        if len(values) != self.kSize:
            raise ValueError("vector size mismatch")
        return type(self)(*(operation(a, b) for a, b in zip(self, values)))

    def __add__(self, other):
        return self._apply(other, lambda a, b: a + b)

    def __sub__(self, other):
        return self._apply(other, lambda a, b: a - b)

    def __mul__(self, other):
        return self._apply(other, lambda a, b: a * b)

    __rmul__ = __mul__

    def __truediv__(self, other):
        return self._apply(other, lambda a, b: a / b)

    def __neg__(self):
        return type(self)(*(-value for value in self))

    x = property(lambda self: self[0])
    y = property(lambda self: self[1])


class float2(_Vector):
    kSize = 2


class float3(_Vector):
    kSize = 3
    z = property(lambda self: self[2])


class float4(_Vector):
    kSize = 4
    z = property(lambda self: self[2])
    w = property(lambda self: self[3])


def _materialProperty(name, vector=None):
    def get(self):
        value = self._native("material.get", self._index, name)
        return vector(value) if vector else value

    def set(self, value):
        self._native("material.set", self._index, name, value)

    return property(get, set)


class Material:
    __slots__ = ("_native", "_index")

    def __init__(self, name):
        self._native = _activeBuilder._native
        self._index = self._native("material.create", name)

    @classmethod
    def _fromIndex(cls, native, index):
        material = cls.__new__(cls)
        material._native = native
        material._index = index
        return material

    name = _materialProperty("name")
    baseColor = _materialProperty("baseColor", float4)
    specularParams = _materialProperty("specularParams", float4)
    emissiveColor = _materialProperty("emissiveColor", float3)
    transmissionColor = _materialProperty("transmissionColor", float3)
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
    volumeAbsorption = _materialProperty("volumeAbsorption", float3)


StandardMaterial = Material


class Camera:
    __slots__ = ("name", "position", "target", "up", "focalLength", "frameHeight",
                 "nearPlane", "farPlane", "apertureRadius", "focalDistance", "animated")

    def __init__(self, name=""):
        self.name = name
        self.position = float3(0)
        self.target = float3(0, 0, -1)
        self.up = float3(0, 1, 0)
        self.focalLength = 21.0
        self.frameHeight = 24.0
        self.nearPlane = 0.1
        self.farPlane = 1000.0
        self.apertureRadius = 0.0
        self.focalDistance = 1e6
        self.animated = False


class PointLight:
    __slots__ = ("name", "position", "direction", "intensity", "openingAngle", "penumbraAngle")

    def __init__(self, name=""):
        self.name = name
        self.position = float3(0)
        self.direction = float3(0, 0, -1)
        self.intensity = float3(1)
        self.openingAngle = math.pi
        self.penumbraAngle = 0.0


class DirectionalLight(PointLight):
    __slots__ = ()


class TriangleMesh:
    __slots__ = ("_index",)

    @staticmethod
    def createFromFile(filename):
        mesh = TriangleMesh()
        mesh._index = _activeBuilder._native("mesh.load", str(_activeBuilder._resolve(filename)))
        return mesh


class Transform:
    __slots__ = ("translation", "rotationEuler", "scaling")

    def __init__(self):
        self.translation = float3(0)
        self.rotationEuler = float3(0)
        self.scaling = float3(1)


class SceneBuilder:
    __slots__ = ("_native", "_paths", "_cameras", "_lights")

    def __init__(self, native):
        self._native = native
        self._paths = []
        self._cameras = []
        self._lights = []

    def _resolve(self, filename):
        path = Path(filename)
        return (self._paths[-1].parent / path).resolve() if not path.is_absolute() else path.resolve()

    def importScene(self, filename):
        path = self._resolve(filename)
        if path.suffix.lower() == ".pyscene":
            _execute(path, self)
        else:
            self._native("scene.import", str(path))

    @property
    def materials(self):
        return [Material._fromIndex(self._native, index) for index in range(self._native("materials.count"))]

    def getMaterial(self, name):
        return Material._fromIndex(self._native, self._native("material.find", name))

    def addNode(self, name, transform=None, parent=-1):
        transform = Transform() if transform is None else transform
        return self._native("node.add", name, transform.translation, transform.rotationEuler, transform.scaling, parent)

    def addTriangleMesh(self, mesh, material):
        return self._native("mesh.add", mesh._index, material._index)

    def addMeshInstance(self, node, mesh):
        self._native("mesh.instance", node, mesh)

    def addCamera(self, camera):
        self._cameras.append(camera)
        return len(self._cameras) - 1

    def addLight(self, light):
        self._lights.append(light)
        return len(self._lights) - 1

    def loadEnvMap(self, filename):
        self._native("environment.load", str(self._resolve(filename)))


def _execute(path, builder):
    global _activeBuilder
    path = Path(path).resolve()
    if path in builder._paths:
        raise ValueError(f"recursive pyscene import: {path}")
    previous = _activeBuilder
    _activeBuilder = builder
    builder._paths.append(path)
    directory = str(path.parent)
    sys.path.insert(0, directory)
    try:
        namespace = {name: globals()[name] for name in __all__}
        namespace.update(sceneBuilder=builder, __file__=str(path), __name__="__pyscene__")
        with tokenize.open(path) as source:
            exec(compile(source.read(), str(path), "exec"), namespace)
    finally:
        sys.path.remove(directory)
        builder._paths.pop()
        _activeBuilder = previous


def _loadScene(filename, native):
    builder = SceneBuilder(native)
    _execute(filename, builder)
    if builder._cameras:
        native("camera.set", builder._cameras[0])
    for light in builder._lights:
        native("light.add", light, isinstance(light, DirectionalLight))
