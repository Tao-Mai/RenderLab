from copy import copy
from typing import Generator, Literal

from pydantic import Field

from engine.algorithms.control_variates.pipeline import ControlOptions, ControlVariates
from engine.algorithms.minimal.reference import kDefaultReferenceSpp, kReferenceStage, referenceStage
from engine.algorithms.shared.experiments import kMaxExperimentSpp, pipelineStage, sampleBudget
from engine.algorithms.shared.pipeline import Options
from engine.experiment import ExperimentContext, ExperimentDefinition, ExperimentStage, evaluateImage
from engine.scene import StandardMaterial


kCheckpointSpp = 16


class MaterialEditSettings(Options):
    materialId: str = Field(
        "", title="Material ID", description="Empty selects the first non-emissive material with editable roughness."
    )
    roughness: float = Field(0.35, ge=0.0, le=1.0, title="Edited roughness")
    reconstruction: Literal["Weighted", "Uniform", "CrossWeighted", "Primal"] = Field(
        "Weighted", title="Edit reconstruction"
    )
    controlSpp: int = Field(256, ge=4, le=kMaxExperimentSpp, multiple_of=2, title="Control spp")
    targetSpp: int = Field(64, ge=1, le=kMaxExperimentSpp, title="Edited spp")
    referenceSpp: int = Field(kDefaultReferenceSpp, ge=1, le=kMaxExperimentSpp, title="Reference spp")


def _editableMaterial(context: ExperimentContext, materialId: str) -> StandardMaterial | None:
    materials = context.scene.materials
    if materialId:
        material = materials.get(materialId)
        return material if material is not None and material.specularTexture is None else None

    return next(
        (material for material in materials.values() if not material.isEmissive and material.specularTexture is None),
        None,
    )


def _validateMaterialEdit(
    context: ExperimentContext, settings: MaterialEditSettings, _options: ControlOptions
) -> str | None:
    material = _editableMaterial(context, settings.materialId)
    if material is None:
        if settings.materialId:
            return f"Material {settings.materialId!r} must have editable roughness"
        return "Scene has no material with editable roughness"
    if material.roughness == settings.roughness:
        return f"Material {material.id!r} already has roughness {settings.roughness:g}"
    return None


def materialEditStages(
    context: ExperimentContext, settings: MaterialEditSettings, options: ControlOptions
) -> Generator[ExperimentStage, None, None]:
    material = _editableMaterial(context, settings.materialId)
    assert material is not None  # Validated before the stages are created.
    materialId = material.id

    base = options.model_copy(update={
        "accumulate": True, "mode": "ReRendering", "reconstruction": settings.reconstruction,
        "controlSamples": settings.controlSpp,
    })
    color = tuple(material.baseColor)[:3]
    edited = material.withSurfaceParameters(color, settings.roughness, material.indexOfRefraction)
    edit = {"materialId": materialId, "before": material.roughness, "after": edited.roughness}
    editedScene = copy(context.scene)
    editedScene.materials = {**context.scene.materials, materialId: edited}
    yield referenceStage(
        context, editedScene, base.maxBounces, settings.referenceSpp, metadata={"roughnessEdit": edit},
    )

    pipeline = ControlVariates(context.device, base, context.extent)
    pipeline.setScene(context.store, context.scene)
    yield pipelineStage(
        context, "Control capture", pipeline, sampleBudget(lambda: pipeline.controlCount, settings.controlSpp),
    )

    pipeline.editSurface(materialId, color, settings.roughness, material.indexOfRefraction)
    yield pipelineStage(
        context, "Edited render", pipeline,
        sampleBudget(lambda: pipeline.sampleCount, settings.targetSpp, kCheckpointSpp),
        reference=kReferenceStage, evaluate=evaluateImage, metadata={"roughnessEdit": edit},
    )


kMaterialEditExperiment = ExperimentDefinition(
    "Material re-rendering", MaterialEditSettings, materialEditStages, validateStart=_validateMaterialEdit
)
