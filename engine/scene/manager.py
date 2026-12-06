from typing import TYPE_CHECKING

from engine.scene.material import StandardMaterial
from engine.scene.simulation import SceneSimulation
from engine.scene.store import (
    AssetStore,
    EnvironmentAsset,
    MeshAsset,
    SamplerAsset,
    SceneAsset,
    SceneLayerAsset,
    TextureAsset,
)
from physics import PhysicsSettings

if TYPE_CHECKING:
    from engine.config import SceneConfig


class SceneAssets:
    """Resolve scene references without opening geometry or texture binaries."""

    def __init__(self, store: AssetStore, sceneId: str, layerId: str):
        scene = store.get(SceneAsset, sceneId)
        self.id = sceneId
        self.camera = scene.camera.snapshot()
        self.cameraCaptures = [capture.snapshot() for capture in scene.cameraCaptures]
        self.kind = scene.kind
        self.defaultLayer = scene.defaultLayer
        self.layer: SceneLayerAsset | None = None

        parts: list[SceneAsset | SceneLayerAsset] = [scene]
        if layerId:
            self.layer = store.get(SceneLayerAsset, layerId)
            if self.layer.baseScene != sceneId:
                raise ValueError(f"Layer {layerId} does not target scene {sceneId}")
            parts.append(self.layer)

        self.objects = [obj for part in parts for obj in part.objects]
        self.transforms = tuple(obj.transform for obj in self.objects)
        self.lights = [light for part in parts for light in part.analyticLights]

        self.meshes: dict[str, MeshAsset] = {
            obj.meshId: store.get(MeshAsset, obj.meshId) for obj in self.objects
        }
        self.materials: dict[str, StandardMaterial] = {
            submesh.materialId: store.get(StandardMaterial, submesh.materialId)
            for mesh in self.meshes.values()
            for submesh in mesh.submeshes
        }

        bindings = [
            binding for material in self.materials.values() for binding in material.textureBindings()
        ]

        self.environment: EnvironmentAsset | None = None
        if scene.environmentMap is not None:
            self.environment = store.get(EnvironmentAsset, scene.environmentMap)
            bindings.append(self.environment.radiance)

        self.textures: dict[str, TextureAsset] = {}
        self.samplers: dict[str, SamplerAsset] = {}
        for binding in bindings:
            self.textures[binding.textureId] = store.get(TextureAsset, binding.textureId)
            self.samplers[binding.samplerId] = store.get(SamplerAsset, binding.samplerId)


class SceneManager:
    def __init__(self, store: AssetStore, settings: "SceneConfig", physicsSettings: PhysicsSettings):
        self.store = store
        self.settings = settings
        self.physicsSettings = physicsSettings

        self.layers: dict[str, list[SceneLayerAsset]] = {}
        for layer in store.all(SceneLayerAsset):
            self.layers.setdefault(layer.baseScene, []).append(layer)
        for layers in self.layers.values():
            layers.sort(key=lambda layer: (len(layer.analyticLights), layer.name))

        self.sceneIds = store.sceneIds("Environment")
        self.load(self.settings.initialScene)

    def load(self, sceneId: str):
        scene = self.store.get(SceneAsset, sceneId)
        if scene.defaultLayer is not None and not scene.defaultLayer:
            raise ValueError(f"Empty default layer ID in scene {sceneId}")

        layerId = scene.defaultLayer or ""
        selection = self.settings.layerSelections.get(sceneId)
        if selection is not None:
            layerId = selection

        self._setActive(SceneAssets(self.store, sceneId, layerId))
        self.settings.initialScene = sceneId

    def setLayer(self, layerId: str):
        scene = self.active
        updated = SceneAssets(self.store, scene.id, layerId)
        updated.camera = scene.camera
        self._setActive(updated)

        selections = self.settings.layerSelections
        if layerId:
            selections[scene.id] = layerId
        else:
            selections.pop(scene.id, None)

    def _setActive(self, scene: SceneAssets):
        simulation = SceneSimulation(scene, self.physicsSettings)
        self.active = scene
        self.simulation = simulation

    def captureCamera(self):
        scene = self.active
        capture = scene.camera.snapshot()

        self.store.saveCameraCapture(scene.id, capture)
        scene.cameraCaptures.append(capture)

    def loadCamera(self, index: int):
        self.active.camera = self.active.cameraCaptures[index].snapshot()
