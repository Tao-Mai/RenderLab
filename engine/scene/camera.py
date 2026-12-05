import math

import slangpy as spy

from engine.common import AssetModel, Float3


kPitchLimit = 89.0
kMinFieldOfView = 20.0
kMaxFieldOfView = 90.0
kScrollDegrees = 2.0
kMaxMovementSeconds = 0.1


class Camera(AssetModel):
    position: Float3
    yaw: float
    pitch: float

    fieldOfView: float
    lensRadius: float
    focalDistance: float
    nearPlane: float
    farPlane: float

    mouseSensitivity: float
    speed: float
    sprintMultiplier: float

    def snapshot(self) -> "Camera":
        return self.model_copy(update={"position": spy.float3(self.position)})

    def axes(self) -> tuple[spy.float3, spy.float3, spy.float3]:
        yaw, pitch = math.radians(self.yaw), math.radians(self.pitch)

        forward = spy.float3(
            math.cos(yaw) * math.cos(pitch), math.sin(pitch), math.sin(yaw) * math.cos(pitch)
        )
        right = spy.float3(-math.sin(yaw), 0, math.cos(yaw))

        return forward, right, spy.math.cross(right, forward)

    def viewMatrix(self) -> spy.float4x4:
        forward, _, up = self.axes()
        return spy.math.matrix_from_look_at(self.position, self.position + forward, up)

    def projectionMatrix(self, aspect: float) -> spy.float4x4:
        return spy.math.perspective(
            math.radians(self.fieldOfView), aspect, self.nearPlane, self.farPlane
        )

    def navigate(
        self,
        mouseDelta: tuple[float, float],
        scroll: float,
        movement: tuple[int, int, int],
        sprint: bool,
        deltaSeconds: float,
    ):
        self.yaw += mouseDelta[0] * self.mouseSensitivity
        pitch = self.pitch - mouseDelta[1] * self.mouseSensitivity
        self.pitch = max(-kPitchLimit, min(kPitchLimit, pitch))

        fov = self.fieldOfView - scroll * kScrollDegrees
        self.fieldOfView = max(kMinFieldOfView, min(kMaxFieldOfView, fov))

        if any(movement):
            forward, right, up = self.axes()
            direction = spy.math.normalize(
                forward * movement[0] + right * movement[1] + up * movement[2]
            )

            speed = self.speed * (self.sprintMultiplier if sprint else 1.0)
            self.position = self.position + direction * speed * min(deltaSeconds, kMaxMovementSeconds)
