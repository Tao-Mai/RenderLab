from enum import Enum
from typing import ClassVar, Iterator

from pydantic import Field, StrictBool, field_validator

from engine.common import AssetBase, AssetModel, Float3, Float4


class ShadingModel(Enum):
    MetalRough = "MetalRough"
    SpecGloss = "SpecGloss"


class AlphaMode(Enum):
    Opaque = "Opaque"
    Mask = "Mask"


class TextureBinding(AssetModel, frozen=True):
    textureId: str
    samplerId: str = "linearRepeat"


class StandardMaterial(AssetBase):
    folder: ClassVar[str] = "Material"

    shadingModel: ShadingModel
    baseColor: Float4
    specularParams: Float4

    emissiveColor: Float3
    emissiveFactor: float = Field(ge=0)
    transmissionColor: Float3
    diffuseTransmission: float = Field(ge=0, le=1)
    specularTransmission: float = Field(ge=0, le=1)
    indexOfRefraction: float = Field(ge=1)

    normalScale: float = Field(ge=0)
    alphaMode: AlphaMode
    alphaCutoff: float = Field(ge=0, le=1)
    doubleSided: StrictBool
    thinSurface: StrictBool

    baseColorTexture: TextureBinding | None
    specularTexture: TextureBinding | None
    emissiveTexture: TextureBinding | None
    normalTexture: TextureBinding | None
    transmissionTexture: TextureBinding | None

    @field_validator("baseColor", "specularParams", "transmissionColor")
    @classmethod
    def normalizedChannels(cls, color):
        if not all(0 <= channel <= 1 for channel in color):
            raise ValueError("Material channels must be in [0, 1]")
        return color

    @field_validator("emissiveColor")
    @classmethod
    def nonnegativeEmission(cls, color):
        if any(channel < 0 for channel in color):
            raise ValueError("Emission must be nonnegative")
        return color

    @classmethod
    def default(cls, name: str, **overrides) -> "StandardMaterial":
        defaults = {
            "id": name,
            "shadingModel": ShadingModel.MetalRough,
            "baseColor": [1.0, 1.0, 1.0, 1.0],
            "specularParams": [0.0, 1.0, 0.0, 1.0],
            "emissiveColor": [0.0, 0.0, 0.0],
            "emissiveFactor": 1.0,
            "transmissionColor": [1.0, 1.0, 1.0],
            "diffuseTransmission": 0.0,
            "specularTransmission": 0.0,
            "indexOfRefraction": 1.5,
            "normalScale": 1.0,
            "alphaMode": AlphaMode.Opaque,
            "alphaCutoff": 0.5,
            "doubleSided": False,
            "thinSurface": False,
            "baseColorTexture": None,
            "specularTexture": None,
            "emissiveTexture": None,
            "normalTexture": None,
            "transmissionTexture": None,
        }
        return cls.model_validate(defaults | overrides)

    @classmethod
    def builtin(cls, assetId: str) -> "StandardMaterial | None":
        if assetId == "white":
            return cls.default(assetId, specularParams=[0.0, 0.4, 0.0, 1.0])
        return None

    def updated(self, **overrides) -> "StandardMaterial":
        return type(self).model_validate(self.model_dump(mode="json") | overrides)

    @property
    def isEmissive(self) -> bool:
        return self.emissiveFactor > 0 and (
            self.emissiveTexture is not None or any(channel > 0 for channel in self.emissiveColor)
        )

    @property
    def roughness(self) -> float:
        if self.shadingModel == ShadingModel.MetalRough:
            return self.specularParams[1]
        return 1.0 - self.specularParams[3]

    def withSurfaceParameters(
        self, rgb: tuple[float, float, float], roughness: float, indexOfRefraction: float
    ) -> "StandardMaterial":
        params = list(self.specularParams)
        if self.shadingModel == ShadingModel.MetalRough:
            params[1] = roughness
        else:
            params[3] = 1.0 - roughness
        return self.updated(
            baseColor=[*rgb, self.baseColor[3]],
            specularParams=params,
            indexOfRefraction=indexOfRefraction,
        )

    def textureBindings(self) -> Iterator[TextureBinding]:
        for binding in (
            self.baseColorTexture,
            self.specularTexture,
            self.emissiveTexture,
            self.normalTexture,
            self.transmissionTexture,
        ):
            if binding is not None:
                yield binding
