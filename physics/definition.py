from math import hypot
from typing import Annotated, Literal

from pydantic import BaseModel, ConfigDict, Field, field_validator


Vector3 = tuple[float, float, float]
Quaternion = tuple[float, float, float, float]


class PhysicsModel(BaseModel):
    model_config = ConfigDict(extra="forbid", allow_inf_nan=False, frozen=True)


class PhysicsSettings(PhysicsModel):
    gravity: Vector3
    stepSeconds: float = Field(gt=0)
    maxSubsteps: int = Field(gt=0)


class SphereCollider(PhysicsModel):
    kind: Literal["sphere"]
    radius: float = Field(gt=0)


class PlaneCollider(PhysicsModel):
    kind: Literal["plane"]
    normal: Vector3

    @field_validator("normal")
    @classmethod
    def validNormal(cls, normal: Vector3) -> Vector3:
        if not hypot(*normal):
            raise ValueError("Plane normal must be nonzero")
        return normal


ColliderDesc = Annotated[SphereCollider | PlaneCollider, Field(discriminator="kind")]


class StaticBodyDesc(PhysicsModel):
    kind: Literal["rigid"]
    motionType: Literal["static"]
    collider: ColliderDesc
    restitution: float = Field(default=0.0, ge=0, le=1)


class DynamicBodyDesc(PhysicsModel):
    kind: Literal["rigid"]
    motionType: Literal["dynamic"]
    collider: SphereCollider
    mass: float = Field(gt=0)
    restitution: float = Field(default=0.0, ge=0, le=1)
    linearVelocity: Vector3 = (0.0, 0.0, 0.0)


RigidBodyDesc = Annotated[StaticBodyDesc | DynamicBodyDesc, Field(discriminator="motionType")]
PhysicsDesc = RigidBodyDesc
