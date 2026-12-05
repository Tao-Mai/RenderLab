from pathlib import Path

import assimp_py as ai
import numpy as np

from engine.importer.batch import ImportBatch
from engine.importer.formats.fbx import FbxTexture, readFbxMetadata
from engine.importer.scene import Instance, SourceScene, primitive
from engine.importer.texture import binding, importTexture
from engine.scene import StandardMaterial

kFlags = (
    ai.Process_Triangulate
    | ai.Process_SortByPType
    | ai.Process_FindInvalidData
    | ai.Process_GenNormals
    | ai.Process_FlipUVs
    | ai.Process_TransformUVCoords
    | ai.Process_JoinIdenticalVertices
)


def readMaterial(
    batch: ImportBatch, source: Path, data: dict, slots: dict[tuple[str, int], FbxTexture]
):
    name = data.get("NAME", "")
    opacity = data.get("OPACITY", 1.0)
    sg = source.suffix.lower() == ".obj"
    textures = data["TEXTURES"]

    def texture(usage, space):
        paths = textures.get(usage, [])
        if len(paths) > 1:
            raise ValueError(f"Layered texture in {source}: {paths}")
        if paths:
            path = source.parent / paths[0].replace("\\", "/")
            slot = slots.get((name, usage))
            if slot and slot.embedded:
                path = slot.embedded
            return binding(importTexture(batch, path, space), slot.sampler if slot else "linearRepeat")

    diffuse = texture(ai.TextureType_DIFFUSE, "Srgb")
    normal = texture(ai.TextureType_NORMALS, "Linear")
    if sg:
        for slot in (ai.TextureType_HEIGHT, ai.TextureType_DISPLACEMENT):
            normal = texture(slot, "Linear") or normal

    gloss = 1 - np.sqrt(2 / (2 + data.get("SHININESS", 0))) if sg else 1
    return StandardMaterial.default(
        name,
        shadingModel="SpecGloss" if sg else "MetalRough",
        baseColor=[*data.get("COLOR_DIFFUSE", [1] * 3)[:3], opacity],
        specularParams=[*data.get("COLOR_SPECULAR", [0] * 3)[:3], gloss],
        emissiveColor=data.get("COLOR_EMISSIVE", [0] * 3)[:3],
        emissiveFactor=data.get("EMISSIVE_INTENSITY", 1),
        baseColorTexture=diffuse,
        normalTexture=normal,
        specularTexture=texture(ai.TextureType_SPECULAR, "Srgb" if sg else "Linear"),
        emissiveTexture=texture(ai.TextureType_EMISSIVE, "Srgb"),
        indexOfRefraction=data.get("REFRACTI", 1.5),
        specularTransmission=1 - opacity,
        doubleSided=bool(data.get("TWOSIDED")) or "doublesided" in name.lower().split(".")[1:],
        alphaMode="Mask" if diffuse or opacity < 0.5 else "Opaque",
    )


def readAssimp(batch: ImportBatch, path: Path, geometryOnly: bool = False) -> SourceScene:
    source = ai.import_file(str(path), kFlags)
    scene = SourceScene()
    default = StandardMaterial.default("")
    if not geometryOnly:
        slots = readFbxMetadata(batch, path, scene) if path.suffix.lower() == ".fbx" else {}
        scene.materials = [readMaterial(batch, path, m, slots) for m in source.materials]

    for mesh in source.meshes:
        parts = []
        if mesh.num_indices and mesh.num_indices == mesh.num_faces * 3:
            uv = (
                np.asarray(mesh.texcoords[0]).reshape(mesh.num_vertices, -1)[:, :2]
                if mesh.texcoords
                else None
            )
            normals = np.asarray(mesh.normals).reshape(-1, 3) if mesh.normals is not None else None
            part = primitive(
                mesh.vertices,
                mesh.indices,
                default if geometryOnly else scene.materials[mesh.material_index],
                normals,
                uv,
            )
            if part is not None:
                parts.append(part)
        scene.meshes.append(parts)

    def visit(node, parent):
        world = parent @ node.transformation
        for index in node.mesh_indices:
            name = node.name if len(node.mesh_indices) == 1 else f"{node.name}_{index}"
            scene.instances.append(Instance(name, index, world))
        for child in node.children:
            visit(child, world)

    visit(source.root_node, np.eye(4))
    return scene
