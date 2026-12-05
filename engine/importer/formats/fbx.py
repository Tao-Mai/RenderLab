import warnings
from dataclasses import dataclass
from pathlib import Path

import assimp_py as ai
import numpy as np
import ufbx

from engine.importer.batch import ImportBatch
from engine.importer.scene import SourceCamera, SourceLight, SourceScene, quatMatrix
from engine.scene import SamplerAsset

kTextureUses = {
    "DiffuseColor": ai.TextureType_DIFFUSE,
    "NormalMap": ai.TextureType_NORMALS,
    "SpecularColor": ai.TextureType_SPECULAR,
    "EmissiveColor": ai.TextureType_EMISSIVE,
    "Bump": ai.TextureType_HEIGHT,
    "DisplacementColor": ai.TextureType_DISPLACEMENT,
}


@dataclass(frozen=True)
class FbxTexture:
    embedded: Path | None
    sampler: str


def readFbxMetadata(
    batch: ImportBatch, path: Path, target: SourceScene
) -> dict[tuple[str, int], FbxTexture]:
    # assimp-py exposes geometry and materials. ufbx supplies camera/light
    # attributes, per-slot addressing and embedded images from the same file.
    slots = {}
    embedded = {}
    samplers = {}
    with ufbx.Scene.load_file(str(path)) as scene:
        if scene.skin_deformers:
            raise ValueError(f"Only static FBX meshes are supported: {path}")
        for node in scene.nodes:
            camera, source = node.camera, node.light
            if camera is None and source is None:
                continue
            geom = node.geometry_transform
            local = np.eye(4)
            q = geom.rotation
            local[:3, :3] = quatMatrix((q.x, q.y, q.z, q.w)) @ np.diag(list(geom.scale))
            local[:3, 3] = list(geom.translation)
            world = node.node_to_world.T @ local
            if camera is not None and target.camera is None:
                if camera.projection_mode != ufbx.ProjectionMode.PROJECTION_MODE_PERSPECTIVE:
                    raise ValueError(f"Orthographic editor camera in {path}")
                # FBX cameras look along their local positive X axis.
                target.camera = SourceCamera(
                    world[:3, 3],
                    world[:3, 0],
                    camera.field_of_view_deg.y,
                    camera.near_plane,
                    camera.far_plane,
                )
            if source is None:
                continue
            types = ufbx.LightType
            if source.type not in (types.LIGHT_POINT, types.LIGHT_SPOT, types.LIGHT_DIRECTIONAL):
                warnings.warn(f"Unsupported FBX light {node.name}: {source.type}")
                continue
            spot = source.type == types.LIGHT_SPOT
            opening = np.radians(source.outer_angle / 2) if spot else np.pi
            penumbra = opening - np.radians(source.inner_angle / 2) if spot else 0.0
            rgb = np.array(list(source.color)) * source.intensity
            intensity = float(rgb.max())
            target.lights.append(
                SourceLight(
                    node.name,
                    source.type == types.LIGHT_DIRECTIONAL,
                    world[:3, 3],
                    world[:3, :3] @ list(source.local_direction),
                    rgb / intensity if intensity else rgb,
                    intensity,
                    opening,
                    penumbra,
                )
            )

        for surface in scene.materials:
            for slot in surface.textures:
                usage = kTextureUses.get(slot.material_prop)
                if usage is None:
                    continue
                texture = slot.texture
                filename = texture.relative_filename or texture.filename
                if filename not in embedded:
                    content = texture.content
                    embedded[filename] = (
                        batch.embeddedImage(path, len(embedded), Path(filename).suffix, content)
                        if content
                        else None
                    )
                modes = tuple(
                    "wrap" if mode == ufbx.WrapMode.WRAP_MODE_REPEAT else "clamp_to_edge"
                    for mode in (texture.wrap_u, texture.wrap_v)
                )
                sampler = "linearRepeat"
                if modes != ("wrap", "wrap"):
                    if modes not in samplers:
                        base = batch.store.get(SamplerAsset, "linearRepeat")
                        samplers[modes] = batch.save(
                            base.model_copy(
                                update={
                                    "id": batch.nextId(SamplerAsset, path.stem),
                                    "addressU": modes[0],
                                    "addressV": modes[1],
                                }
                            )
                        )
                    sampler = samplers[modes]
                slots[surface.name, usage] = FbxTexture(embedded[filename], sampler)
    return slots
