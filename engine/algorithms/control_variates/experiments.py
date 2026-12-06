from copy import copy
from typing import Generator, Literal

from pydantic import Field

from engine.algorithms.control_variates.pipeline import ControlOptions, ControlVariates
from engine.algorithms.minimal.reference import kDefaultReferenceSpp, kReferenceStage, referenceStage
from engine.algorithms.shared.experiments import kMaxExperimentSpp, pipelineStage, sampleBudget
from engine.algorithms.shared.pipeline import Options
from engine.experiment import ExperimentContext, ExperimentDefinition, ExperimentStage, evaluateImage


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


def materialEditStages(
    context: ExperimentContext, settings: MaterialEditSettings, options: ControlOptions
) -> Generator[ExperimentStage, None, None]:
    materials = context.scene.materials
    materialId = settings.materialId or next(
        (key for key, material in materials.items() if not material.isEmissive and material.specularTexture is None),
        "",
    )
    material = materials.get(materialId)
    if material is None or material.specularTexture is not None:
        raise ValueError(f"Material {materialId!r} must have editable roughness")
    if material.roughness == settings.roughness:
        raise ValueError(f"Material {materialId!r} already has roughness {settings.roughness:g}")

    base = options.model_copy(update={
        "accumulate": True, "mode": "ReRendering", "reconstruction": settings.reconstruction,
        "controlSamples": settings.controlSpp,
    })
    color = tuple(material.baseColor)[:3]
    edited = material.withSurfaceParameters(color, settings.roughness, material.indexOfRefraction)
    edit = {"materialId": materialId, "before": material.roughness, "after": edited.roughness}
    editedScene = copy(context.scene)
    editedScene.materials = {**materials, materialId: edited}
    yield referenceStage(
        context, editedScene, base.maxBounces, settings.referenceSpp, metadata={"roughnessEdit": edit},
    )

    pipeline = ControlVariates(context.device, base)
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


kMaterialEditExperiment = ExperimentDefinition("Material re-rendering", MaterialEditSettings, materialEditStages)
