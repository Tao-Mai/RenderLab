from dataclasses import dataclass
from pathlib import Path

import numpy as np
import slangpy as spy

from engine.gpu.resources import uploadArray
from engine.scene import AssetStore, MeshGeometry, SceneAssets, Submesh, kVertexFloats


def buildAcceleration(
    device: spy.Device,
    encoder: spy.CommandEncoder,
    kind: spy.AccelerationStructureKind,
    inputs: list[
        spy.AccelerationStructureBuildInputTriangles | spy.AccelerationStructureBuildInputInstances
    ],
) -> tuple[spy.AccelerationStructure, spy.Buffer]:
    desc = spy.AccelerationStructureBuildDesc(
        {
            "inputs": inputs,
            "flags": spy.AccelerationStructureBuildFlags.prefer_fast_trace,
        }
    )
    sizes = device.get_acceleration_structure_sizes(desc)

    result = device.create_acceleration_structure(kind=kind, size=sizes.acceleration_structure_size)
    scratch = device.create_buffer(size=sizes.scratch_size, usage=spy.BufferUsage.unordered_access)
    encoder.build_acceleration_structure(desc, result, None, scratch)

    return result, scratch


@dataclass
class MeshSpan:
    geometry: MeshGeometry
    vertexOffset: int
    indexOffset: int


def buildMeshStructures(
    device: spy.Device, geometry: MeshGeometry, submeshes: list[Submesh]
) -> list[spy.AccelerationStructure]:
    encoder = device.create_command_encoder()
    buildInputs = []
    structures = []

    for submesh in submeshes:
        first = submesh.firstIndex
        indices = geometry.indices[first : first + submesh.indexCount]

        # Each BLAS uses local indices. Keep triangle order identical to the shading index buffer.
        vertexIds, localIndices = np.unique(indices, return_inverse=True)
        positions = np.ascontiguousarray(geometry.vertices[vertexIds, :3])
        indices = localIndices.astype(np.uint32)

        usage = spy.BufferUsage.acceleration_structure_build_input
        vertices = device.create_buffer(data=positions, usage=usage, label="BLAS positions")
        elements = device.create_buffer(data=indices, usage=usage, label="BLAS indices")
        triangles = spy.AccelerationStructureBuildInputTriangles(
            {
                "vertex_buffers": [vertices],
                "vertex_format": spy.Format.rgb32_float,
                "vertex_stride": positions.strides[0],
                "vertex_count": len(positions),
                "index_buffer": elements,
                "index_count": len(indices),
                "index_format": spy.IndexFormat.uint32,
                "flags": spy.AccelerationStructureGeometryFlags.opaque,
            }
        )

        blas, scratch = buildAcceleration(
            device, encoder, spy.AccelerationStructureKind.bottom_level, [triangles]
        )
        structures.append(blas)
        buildInputs.append((vertices, elements, scratch))

    device.wait_for_submit(device.submit_command_buffer(encoder.finish()))
    return structures


class SceneGeometry:
    def __init__(self, device: spy.Device, store: AssetStore, scene: SceneAssets):
        self.spans: dict[str, MeshSpan] = {}
        vertexOffset = indexOffset = 0
        for meshId, mesh in scene.meshes.items():
            geometry = store.readGeometry(mesh)
            self.spans[meshId] = MeshSpan(geometry, vertexOffset, indexOffset)
            vertexOffset += len(geometry.vertices)
            indexOffset += len(geometry.indices)

        if self.spans:
            vertices = np.concatenate([span.geometry.vertices for span in self.spans.values()])
            indices = np.concatenate([span.geometry.indices for span in self.spans.values()])
        else:
            # The shared scene schema has vertex and index descriptors even in an environment-only scene.
            vertices = np.zeros((1, kVertexFloats), dtype=np.float32)
            indices = np.zeros(1, dtype=np.uint32)

        self.vertices = uploadArray(device, vertices, "vertices")
        self.indices = uploadArray(device, indices, "indexData")

        self.blas = {
            meshId: buildMeshStructures(device, span.geometry, scene.meshes[meshId].submeshes)
            for meshId, span in self.spans.items()
        }


class RayPass:
    def __init__(
        self, device: spy.Device, session: spy.SlangSession, source: Path, *, visibilityRays: bool
    ):
        misses = ["missMain"]
        groups = [
            spy.HitGroupDesc(
                hit_group_name="scatter",
                closest_hit_entry_point="closestHitMain",
                any_hit_entry_point="scatterAnyHitMain",
            )
        ]
        entries = ["raygenMain", "missMain", "closestHitMain", "scatterAnyHitMain"]

        if visibilityRays:
            misses.append("visibilityMissMain")
            groups.append(
                spy.HitGroupDesc(
                    hit_group_name="visibility", any_hit_entry_point="visibilityAnyHitMain"
                )
            )
            entries.extend(["visibilityMissMain", "visibilityAnyHitMain"])

        self.program = session.load_program(str(source), entries)
        self.pipeline = device.create_ray_tracing_pipeline(
            program=self.program,
            hit_groups=groups,
            max_recursion=1,
            max_ray_payload_size=16,
            max_attribute_size=8,
        )
        self.table = device.create_shader_table(
            program=self.program,
            ray_gen_entry_points=["raygenMain"],
            miss_entry_points=misses,
            hit_group_names=[group.hit_group_name for group in groups],
        )

        self.root = device.create_root_shader_object(self.program)
        self.vars = spy.ShaderCursor(self.root)

    def dispatch(self, encoder: spy.CommandEncoder, width: int, height: int):
        with encoder.begin_ray_tracing_pass() as rayPass:
            rayPass.bind_pipeline(self.pipeline, self.table, self.root)
            rayPass.dispatch_rays(0, [width, height, 1])
