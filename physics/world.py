from dataclasses import dataclass
from itertools import combinations

import numpy as np

from physics.definition import DynamicBodyDesc, PhysicsDesc, PhysicsSettings, PlaneCollider, Quaternion, Vector3


kBounceSpeedThreshold = 0.5
kCoincidentCenterAxis = np.array((1.0, 0.0, 0.0))


@dataclass(frozen=True)
class Body:
    instanceId: int
    definition: PhysicsDesc
    position: Vector3
    rotation: Quaternion


@dataclass
class _Sphere:
    instanceId: int
    initialPosition: Vector3
    initialVelocity: Vector3
    position: np.ndarray
    velocity: np.ndarray
    radius: float
    inverseMass: float
    restitution: float


@dataclass(frozen=True)
class _Plane:
    origin: np.ndarray
    normal: np.ndarray
    restitution: float


def _planeNormal(normal: Vector3, rotation: Quaternion) -> np.ndarray:
    quaternion = np.array(rotation, dtype=float)
    length = np.linalg.norm(quaternion)
    if length == 0:
        raise ValueError("Plane rotation must be a nonzero quaternion")

    quaternion /= length
    axis, scalar = quaternion[:3], quaternion[3]
    vector = np.asarray(normal, dtype=float)
    vector = vector / np.linalg.norm(vector)
    cross = 2.0 * np.cross(axis, vector)
    return vector + scalar * cross + np.cross(axis, cross)


class PhysicsWorld:
    """Fixed-step, frictionless contact simulation for spheres and static planes."""

    def __init__(self, settings: PhysicsSettings, bodies: list[Body]):
        self._stepSeconds = settings.stepSeconds
        self._gravity = np.asarray(settings.gravity, dtype=float)
        self._spheres: list[_Sphere] = []
        self._dynamic: list[_Sphere] = []
        self._planes: list[_Plane] = []

        for body in bodies:
            definition = body.definition
            collider = definition.collider
            position = np.array(body.position, dtype=float)
            if isinstance(collider, PlaneCollider):
                self._planes.append(_Plane(position, _planeNormal(collider.normal, body.rotation), definition.restitution))
                continue

            dynamic = isinstance(definition, DynamicBodyDesc)
            velocity = definition.linearVelocity if dynamic else (0.0, 0.0, 0.0)
            sphere = _Sphere(
                body.instanceId, body.position, velocity, position, np.array(velocity, dtype=float),
                collider.radius, 1.0 / definition.mass if dynamic else 0.0, definition.restitution,
            )
            self._spheres.append(sphere)
            if dynamic:
                self._dynamic.append(sphere)

    @property
    def hasDynamicBodies(self) -> bool:
        return bool(self._dynamic)

    def reset(self):
        for sphere in self._dynamic:
            sphere.position[:] = sphere.initialPosition
            sphere.velocity[:] = sphere.initialVelocity

    def positions(self) -> dict[int, Vector3]:
        return {sphere.instanceId: tuple(sphere.position.tolist()) for sphere in self._dynamic}

    def step(self):
        for sphere in self._dynamic:
            sphere.velocity += self._gravity * self._stepSeconds
            sphere.position += sphere.velocity * self._stepSeconds

        for first, second in combinations(self._spheres, 2):
            self._resolveSpheres(first, second)
        for sphere in self._dynamic:
            for plane in self._planes:
                self._resolvePlane(sphere, plane)

    @staticmethod
    def _resolvePlane(sphere: _Sphere, plane: _Plane):
        penetration = sphere.radius - float((sphere.position - plane.origin) @ plane.normal)
        if penetration < 0:
            return

        sphere.position += penetration * plane.normal
        speed = float(sphere.velocity @ plane.normal)
        if speed < 0:
            restitution = max(sphere.restitution, plane.restitution) if speed < -kBounceSpeedThreshold else 0.0
            sphere.velocity -= (1.0 + restitution) * speed * plane.normal

    @staticmethod
    def _resolveSpheres(first: _Sphere, second: _Sphere):
        totalInverseMass = first.inverseMass + second.inverseMass
        if totalInverseMass == 0:
            return

        delta = second.position - first.position
        radius = first.radius + second.radius
        distanceSquared = float(delta @ delta)
        if distanceSquared > radius * radius:
            return

        distance = distanceSquared ** 0.5
        normal = delta / distance if distance else kCoincidentCenterAxis
        correction = ((radius - distance) / totalInverseMass) * normal
        first.position -= first.inverseMass * correction
        second.position += second.inverseMass * correction

        speed = float((second.velocity - first.velocity) @ normal)
        if speed < 0:
            restitution = max(first.restitution, second.restitution) if speed < -kBounceSpeedThreshold else 0.0
            impulse = (-(1.0 + restitution) * speed / totalInverseMass) * normal
            first.velocity -= first.inverseMass * impulse
            second.velocity += second.inverseMass * impulse
