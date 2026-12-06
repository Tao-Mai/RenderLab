import math
from dataclasses import dataclass, field

import numpy as np
import slangpy as spy

from engine.common import kShaderRoot
from engine.gpu.raytracing import MeshSpan, SceneGeometry, buildAcceleration
from engine.gpu.resources import (
    MaterialTable,
    createColorSampler,
    structuredBufferCursor,
    uploadArray,
    uploadTexture,
)
from engine.scene import (
    AlphaMode,
    AssetStore,
    Camera,
    LightType,
    MeshAsset,
    SamplerAsset,
    SceneAssets,
    SceneLight,
    StandardMaterial,
    TextureAsset,
)


# GeometryInstanceData flags in Scene/SceneTypes.slang.
kTriangleMesh = 1 << 29
kTransformFlipped = 0x04
kWorldFrontFaceCW = 0x10
kInvalidLightIndex = 0xFFFFFFFF
kSceneMask = 0x01
kEmissiveShader = kShaderRoot / "Scene/Lights/BuildTriangleList.cs.slang"


def analyticLight(light: SceneLight) -> dict:
    kind = light.kind
    transform = light.transform
    rotation = spy.math.matrix_from_quat(
        spy.math.normalize(spy.quatf(*transform.rotation))
    ).to_numpy()[:3, :3]
    direction = -rotation[:, 2]
    intensity = light.intensity
    opening = light.openingAngle if kind == LightType.Point else math.pi

    area = 0.0
    matrix = np.eye(4, dtype=np.float32)
    if kind == LightType.Rectangle:
        width, height = light.areaSize
        if min(width, height) <= 0:
            raise ValueError(f"Invalid area of light {light.name}")
        area = width * height
        intensity /= area
        matrix[:3, 0] = rotation[:, 0] * (0.5 * width)
        matrix[:3, 1] = rotation[:, 1] * (0.5 * height)
        matrix[:3, 2] = direction
        matrix[:3, 3] = transform.position

    transMat = spy.float4x4(matrix)
    return {
        "posW": spy.float3(*transform.position),
        "type": int(kind),
        "dirW": spy.float3(*direction),
        "openingAngle": opening,
        "intensity": spy.float3(*light.color) * intensity,
        "cosOpeningAngle": math.cos(opening),
        "penumbraAngle": light.penumbraAngle if kind == LightType.Point else 0.0,
        "surfaceArea": area,
        "transMat": transMat,
        "transMatIT": spy.math.transpose(spy.math.inverse(transMat)),
    }


@dataclass
class InstanceData:
    matrices: list[np.ndarray] = field(default_factory=list)
    records: list[dict[str, int]] = field(default_factory=list)
    descriptors: list[dict] = field(default_factory=list)
    lightOffsets: list[int] = field(default_factory=list)
    emissiveMeshes: list[dict[str, int]] = field(default_factory=list)
    triangleCount: int = 0

    def addMesh(
        self,
        model: np.ndarray,
        mesh: MeshAsset,
        span: MeshSpan,
        structures: list[spy.AccelerationStructure],
        materials: MaterialTable,
        materialAssets: dict[str, StandardMaterial],
    ):
        matrixIndex = len(self.matrices)
        self.matrices.append(model)

        flags = kTriangleMesh
        if np.linalg.det(model[:3, :3]) < 0:
            flags |= kTransformFlipped | kWorldFrontFaceCW

        for group, submesh in enumerate(mesh.submeshes):
            instanceId = len(self.records)
            materialId = submesh.materialId
            material = materialAssets[materialId]
            materialIndex = materials.indices[materialId]

            self.records.append(
                {
                    "flags": flags,
                    "globalMatrixID": matrixIndex,
                    "materialID": materialIndex,
                    "geometryID": group,
                    "vbOffset": span.vertexOffset,
                    "ibOffset": span.indexOffset + submesh.firstIndex,
                    "instanceIndex": instanceId,
                    "geometryIndex": 0,
                }
            )

            instanceFlags = spy.AccelerationStructureInstanceFlags
            opaque = material.alphaMode == AlphaMode.Opaque
            self.descriptors.append(
                {
                    "transform": spy.float3x4(np.ascontiguousarray(model[:3])),
                    "instance_id": instanceId,
                    "instance_mask": kSceneMask,
                    "flags": instanceFlags.triangle_facing_cull_disable
                    | (instanceFlags.force_opaque if opaque else instanceFlags.no_opaque),
                    "acceleration_structure": structures[group].handle,
                }
            )

            if material.isEmissive:
                count = submesh.indexCount // 3
                self.emissiveMeshes.append(
                    dict(
                        gInstanceID=instanceId,
                        gMaterialID=materialIndex,
                        gTriangleCount=count,
                        gTriangleOffset=self.triangleCount,
                    )
                )
                self.lightOffsets.append(self.triangleCount)
                self.triangleCount += count
            else:
                self.lightOffsets.append(kInvalidLightIndex)


def buildTopLevel(device: spy.Device, descriptors: list[dict]) -> spy.AccelerationStructure:
    # A masked, inactive instance represents an empty acceleration structure on both backends.
    descriptors = descriptors or [{"instance_mask": 0}]
    instances = device.create_acceleration_structure_instance_list(len(descriptors))
    instances.write(0, descriptors)

    encoder = device.create_command_encoder()
    tlas, scratch = buildAcceleration(
        device,
        encoder,
        spy.AccelerationStructureKind.top_level,
        [instances.build_input_instances()],
    )
    device.wait_for_submit(device.submit_command_buffer(encoder.finish()))
    return tlas


def buildEmissiveTriangles(
    device: spy.Device,
    session: spy.SlangSession,
    field: spy.ReflectionCursor,
    instances: InstanceData,
    geometry: dict[str, spy.Buffer],
) -> spy.Buffer:
    triangles = device.create_buffer(
        resource_type_layout=field,
        element_count=max(1, instances.triangleCount),
        usage=spy.BufferUsage.shader_resource | spy.BufferUsage.unordered_access,
        label="triangleData",
    )
    if instances.emissiveMeshes:
        program = session.load_program(str(kEmissiveShader), ["buildTriangleList"])
        kernel = device.create_compute_kernel(program)
        encoder = device.create_command_encoder()

        for mesh in instances.emissiveMeshes:
            kernel.dispatch(
                thread_count=(mesh["gTriangleCount"], 1, 1),
                command_encoder=encoder,
                vars={"gScene": geometry, "gTriangleData": triangles, "CB": mesh},
            )
        device.submit_command_buffer(encoder.finish())

    return triangles


class GpuScene:
    def __init__(
        self,
        device: spy.Device,
        session: spy.SlangSession,
        reflection: spy.ReflectionCursor,
        store: AssetStore,
        scene: SceneAssets,
        aspectRatio: float,
    ):
        self.device = device
        self._session = session
        self._sceneAssets = scene
        self._transforms = scene.transforms
        self._emissiveField = reflection.lightCollection.triangleData
        self.parameters = device.create_shader_object(reflection.type_layout.element_type_layout)
        self._fields = spy.ShaderCursor(self.parameters)
        self.cameraData = self._fields.camera.data
        self._aspectRatio = aspectRatio
        self.lastCamera: Camera | None = None
        self.viewProj: spy.float4x4 | None = None

        self._initMaterials(reflection, store, scene)
        self._initLights(reflection, scene)
        self._instances, self._geometryBindings = self._initGeometry(reflection, store, scene)
        self._initEmissiveLights()

    def _initMaterials(self, reflection: spy.ReflectionCursor, store: AssetStore, scene: SceneAssets):
        encoder = self.device.create_command_encoder()
        self.materials = MaterialTable(self.device, encoder, reflection.materials, store, scene)
        self.materials.bind(self._fields.materials, reflection.materials)

        if scene.environment:
            binding = scene.environment.radiance
            image = store.get(TextureAsset, binding.textureId)
            sampler = store.get(SamplerAsset, binding.samplerId)
            self._fields.envMap.envMap = uploadTexture(self.device, encoder, store, image)
            self._fields.envMap.envSampler = createColorSampler(self.device, sampler)

        self.device.wait_for_submit(self.device.submit_command_buffer(encoder.finish()))

    def _initLights(self, reflection: spy.ReflectionCursor, scene: SceneAssets):
        lights = [analyticLight(light) for light in scene.lights if light.enabled]
        lights.sort(key=lambda light: light["type"] == LightType.Directional)
        self.localLightCount = sum(light["type"] != LightType.Directional for light in lights)

        lightBuffer = structuredBufferCursor(self.device, reflection.lights, len(lights))
        for index, light in enumerate(lights):
            lightBuffer[index].write(light)
        lightBuffer.apply()

        self._fields.lights = lightBuffer.resource
        self._fields.lightCount = len(lights)

    def _initGeometry(
        self, reflection: spy.ReflectionCursor, store: AssetStore, scene: SceneAssets
    ) -> tuple[InstanceData, dict[str, spy.Buffer]]:
        self.geometry = SceneGeometry(self.device, store, scene)
        instances = InstanceData()

        for obj, transform in zip(scene.objects, self._transforms, strict=True):
            instances.addMesh(
                transform.matrix().to_numpy(),
                scene.meshes[obj.meshId],
                self.geometry.spans[obj.meshId],
                self.geometry.blas[obj.meshId],
                self.materials,
                scene.materials,
            )

        self._fields.rtAccel = buildTopLevel(self.device, instances.descriptors)
        matrices = np.asarray(instances.matrices or [np.eye(4)], dtype=np.float32)
        self._updateBounds(matrices)

        instanceBuffer = structuredBufferCursor(
            self.device, reflection.geometryInstances, len(instances.records)
        )
        for index, record in enumerate(instances.records):
            instanceBuffer[index].write(record)
        instanceBuffer.apply()

        geometry = {
            "worldMatrices": uploadArray(self.device, matrices, "worldMatrices"),
            "geometryInstances": instanceBuffer.resource,
            "vertices": self.geometry.vertices,
            "indexData": self.geometry.indices,
        }
        self._fields.write(geometry)
        self._previousWorldMatrices = geometry["worldMatrices"]
        self._fields.prevWorldMatrices = self._previousWorldMatrices
        self._fields.inverseTransposeWorldMatrices = uploadArray(
            self.device,
            np.linalg.inv(matrices).transpose(0, 2, 1),
            "inverseTransposeWorldMatrices",
        )
        return instances, geometry

    def _updateBounds(self, matrices: np.ndarray):
        scene = self._sceneAssets
        worldBounds = []
        for obj, transform in zip(scene.objects, matrices):
            bounds = scene.meshes[obj.meshId].bounds
            low, high = np.asarray(bounds.min), np.asarray(bounds.max)
            center = transform[:3, :3] @ ((low + high) * 0.5) + transform[:3, 3]
            radius = np.abs(transform[:3, :3]) @ ((high - low) * 0.5)
            worldBounds.extend((center - radius, center + radius))

        bounds = np.asarray(worldBounds or [[0, 0, 0]])
        low, high = bounds.min(axis=0), bounds.max(axis=0)
        self.center = spy.float3(*((low + high) * 0.5))
        self.radius = float(np.linalg.norm(high - low) * 0.5)

    def _initEmissiveLights(self):
        instances = self._instances
        offsets = np.asarray(instances.lightOffsets or [kInvalidLightIndex], dtype=np.uint32)
        self._fields.lightCollection.perMeshInstanceOffset = uploadArray(
            self.device, offsets, "perMeshInstanceOffset"
        )
        self._fields.lightCollection.triangleCount = instances.triangleCount
        self._fields.lightCollection.triangleData = buildEmissiveTriangles(
            self.device,
            self._session,
            self._emissiveField,
            instances,
            self._geometryBindings,
        )

    def updateTransforms(self) -> bool:
        current = self._geometryBindings["worldMatrices"]
        if self._previousWorldMatrices is not current:
            self._fields.prevWorldMatrices = current
            self._previousWorldMatrices = current

        transforms = self._sceneAssets.transforms
        if transforms is self._transforms:
            return False

        matrices = np.asarray([transform.matrix().to_numpy() for transform in transforms], dtype=np.float32)
        instances = self._instances
        descriptors = [
            {**descriptor, "transform": spy.float3x4(np.ascontiguousarray(matrices[record["globalMatrixID"], :3]))}
            for descriptor, record in zip(instances.descriptors, instances.records, strict=True)
        ]
        acceleration = buildTopLevel(self.device, descriptors)
        worldMatrices = uploadArray(self.device, matrices, "worldMatrices")
        normals = uploadArray(
            self.device, np.linalg.inv(matrices).transpose(0, 2, 1), "inverseTransposeWorldMatrices"
        )
        geometry = {**self._geometryBindings, "worldMatrices": worldMatrices}
        if instances.emissiveMeshes:
            self._fields.lightCollection.triangleData = buildEmissiveTriangles(
                self.device, self._session, self._emissiveField, instances, geometry
            )

        self._fields.rtAccel = acceleration
        self._fields.worldMatrices = worldMatrices
        self._fields.inverseTransposeWorldMatrices = normals
        self._geometryBindings = geometry
        self._transforms = transforms
        self._updateBounds(matrices)
        return True

    def updateMaterial(self, material: StandardMaterial):
        self._fields.materials.materialData = self.materials.updateMaterial(self.device, material)

    def updateCamera(self, camera: Camera) -> bool:
        previousCamera = self.lastCamera
        previousViewProj = self.viewProj
        changed = camera != previousCamera

        data = self.cameraData
        if changed:
            forward, right, up = camera.axes()
            halfHeight = math.tan(math.radians(camera.fieldOfView) / 2)
            view = camera.viewMatrix()
            self.viewProj = camera.projectionMatrix(self._aspectRatio) @ view

            data.viewMat = view
            data.viewProjMat = self.viewProj
            data.posW = camera.position
            data.nearZ, data.farZ = camera.nearPlane, camera.farPlane
            data.cameraU = right * (halfHeight * self._aspectRatio)
            data.cameraV = up * halfHeight
            data.cameraW = forward

            self.lastCamera = camera.snapshot()

        # Advance motion history even on the first stationary frame after a move.
        data.prevViewProjMat = self.viewProj if previousCamera is None else previousViewProj
        data.prevPosW = camera.position if previousCamera is None else previousCamera.position
        return changed
