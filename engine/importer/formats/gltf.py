import base64
import warnings
from pathlib import Path
from urllib.parse import unquote

import numpy as np
import slangpy as spy
from pygltflib import GLTF2, Material, PbrMetallicRoughness

from engine.importer.batch import ImportBatch
from engine.importer.scene import (
    Instance,
    SourceCamera,
    SourceLight,
    SourceScene,
    primitive,
    quatMatrix,
)
from engine.importer.texture import (
    ImageData,
    binding,
    importTexture,
    loadImage,
    rgba,
    saveMipChain,
)
from engine.scene import StandardMaterial

kComponents = {5121: "u1", 5123: "<u2", 5125: "<u4", 5126: "<f4"}
kDimensions = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}


class GltfImport:
    def __init__(self, batch: ImportBatch, source: Path, meshOnly: bool = False):
        self.meshOnly = meshOnly
        self.batch = batch
        self.source = source
        self.images = {}
        self.doc = GLTF2.load(source)
        self.buffers = [
            self.doc.get_data_from_buffer_uri(unquote(b.uri) if b.uri else None)
            for b in self.doc.buffers
        ]
        for index, (buffer, data) in enumerate(zip(self.doc.buffers, self.buffers)):
            if data is None or buffer.byteLength <= 0 or len(data) < buffer.byteLength:
                raise ValueError(f"Missing or truncated buffer {index} in {source}")
        for index, view in enumerate(self.doc.bufferViews):
            start = view.byteOffset or 0
            if (
                not 0 <= view.buffer < len(self.buffers)
                or start < 0
                or view.byteLength <= 0
                or start + view.byteLength > self.doc.buffers[view.buffer].byteLength
            ):
                raise ValueError(f"Invalid bounds for buffer view {index} in {source}")

    def accessor(self, index: int, shape: str, components: tuple[int, ...]) -> np.ndarray:
        if index is None or not 0 <= index < len(self.doc.accessors):
            raise ValueError(f"Invalid glTF accessor index {index}")
        attr = self.doc.accessors[index]
        if (
            attr.sparse
            or attr.type != shape
            or attr.componentType not in components
            or attr.bufferView is None
            or not 0 <= attr.bufferView < len(self.doc.bufferViews)
        ):
            raise ValueError(f"Unsupported glTF accessor {index}: {self.source}")
        view = self.doc.bufferViews[attr.bufferView]
        dtype = np.dtype(kComponents[attr.componentType])
        count = kDimensions[shape]
        stride = view.byteStride or count * dtype.itemsize
        offset = attr.byteOffset or 0
        if (
            attr.count < 1
            or offset < 0
            or stride < count * dtype.itemsize
            or (offset + (attr.count - 1) * stride + count * dtype.itemsize > view.byteLength)
        ):
            raise ValueError(f"Invalid bounds for glTF accessor {index}")
        return np.ndarray(
            (attr.count, count),
            dtype,
            self.buffers[view.buffer],
            offset=(view.byteOffset or 0) + offset,
            strides=(stride, dtype.itemsize),
        )

    def texturePath(self, info):
        if isinstance(info, dict):
            index, coords, ext = info["index"], info.get("texCoord", 0), info.get("extensions", {})
        else:
            index, coords, ext = info.index, info.texCoord, info.extensions
        if coords not in (None, 0) or "KHR_texture_transform" in ext:
            raise ValueError("Only untransformed TEXCOORD_0 textures are supported")
        texture = self.doc.textures[index]
        index = texture.extensions.get("MSFT_texture_dds", {}).get("source", texture.source)
        image = self.doc.images[index]
        if image.uri and not image.uri.startswith("data:"):
            return self.source.parent / unquote(image.uri)
        if index in self.images:
            return self.images[index]

        mime = image.mimeType
        if image.uri:
            header, encoded = image.uri.split(",", 1)
            mime, encoding = header[5:].split(";")
            if encoding != "base64":
                raise ValueError(f"Unsupported glTF image encoding {encoding}")
            data = base64.b64decode(encoded, validate=True)
        else:
            view = self.doc.bufferViews[image.bufferView]
            start = view.byteOffset or 0
            data = self.buffers[view.buffer][start : start + view.byteLength]
        suffix = {"image/png": ".png", "image/jpeg": ".jpg", "image/vnd-ms.dds": ".dds"}[mime]
        self.images[index] = self.batch.embeddedImage(self.source, index, suffix, data)
        return self.images[index]

    def texture(self, info, space, factor=(1, 1, 1, 1)):
        if info is not None:
            return binding(importTexture(self.batch, self.texturePath(info), space, factor))

    def specGloss(self, fields, pbr, extension):
        inputs = [
            (pbr.baseColorTexture, "Srgb", fields["baseColor"]),
            (pbr.metallicRoughnessTexture, "Linear", [1, pbr.roughnessFactor, pbr.metallicFactor, 1]),
            (extension.get("specularTexture"), "Linear", [1] * 4),
            (extension.get("specularColorTexture"), "Srgb", [1] * 4),
        ]
        images = []
        for info, space, factor in inputs:
            pixels = (
                rgba(loadImage(self.texturePath(info), space).pixels) if info else np.ones((1, 1, 4))
            )
            images.append(pixels * np.array(factor))
        height, width = np.max([image.shape[:2] for image in images], axis=0)

        def resample(image: np.ndarray) -> np.ndarray:
            if image.shape[:2] in ((height, width), (1, 1)):
                return np.broadcast_to(image, (height, width, 4))
            return np.asarray(
                spy.Bitmap(np.ascontiguousarray(image, dtype=np.float32)).resample(width, height)
            )

        base, params, weight, color = map(resample, images)
        ior = fields["indexOfRefraction"]
        dielectric = np.minimum(
            ((ior - 1) / (ior + 1)) ** 2
            * color[:, :, :3]
            * extension.get("specularColorFactor", [1] * 3),
            1,
        )
        dielectric *= extension.get("specularFactor", 1) * weight[:, :, 3:4]
        metallic = params[:, :, 2:3]
        diffuse = np.concatenate([base[:, :, :3] * (1 - metallic), base[:, :, 3:4]], axis=2)
        specular = np.concatenate(
            [dielectric * (1 - metallic) + base[:, :, :3] * metallic, 1 - params[:, :, 1:2]], axis=2
        )
        fields.update(
            shadingModel="SpecGloss",
            baseColor=diffuse[0, 0].tolist(),
            specularParams=specular[0, 0].tolist(),
        )
        for slot, pixels in (("baseColorTexture", diffuse), ("specularTexture", specular)):
            if any(info is not None for info, _, _ in inputs):
                image = ImageData(pixels.astype(np.float32), "rgba16_float")
                fields[slot] = binding(
                    saveMipChain(self.batch, self.source, image, [image.pixels], False)
                )

    def readMaterial(self, m: Material):
        if m.alphaMode not in ("OPAQUE", "MASK", "BLEND"):
            raise ValueError(f"Unknown glTF alpha mode {m.alphaMode}")
        if m.alphaMode == "BLEND":
            warnings.warn(f"{self.source.name}: importing BLEND as alpha testing")
        pbr = m.pbrMetallicRoughness or PbrMetallicRoughness()
        ext = m.extensions
        base = pbr.baseColorFactor or [1] * 4
        emissive = m.emissiveFactor or [0] * 3
        fields = dict(
            baseColor=base,
            specularParams=[0, pbr.roughnessFactor, pbr.metallicFactor, 1],
            emissiveColor=emissive,
            emissiveTexture=self.texture(m.emissiveTexture, "Srgb", [*emissive, 1]),
            normalTexture=self.texture(m.normalTexture, "Linear"),
            normalScale=m.normalTexture.scale if m.normalTexture else 1,
            emissiveFactor=ext.get("KHR_materials_emissive_strength", {}).get("emissiveStrength", 1),
            indexOfRefraction=ext.get("KHR_materials_ior", {}).get("ior", 1.5),
            alphaMode="Opaque" if m.alphaMode == "OPAQUE" else "Mask",
            alphaCutoff=0.5 if m.alphaCutoff is None else m.alphaCutoff,
            doubleSided=m.doubleSided,
            thinSurface=ext.get("KHR_materials_volume", {}).get("thicknessFactor", 0) == 0,
        )

        if "KHR_materials_pbrSpecularGlossiness" in ext:
            if "KHR_materials_specular" in ext or "KHR_materials_ior" in ext:
                raise ValueError("Specular-glossiness conflicts with Specular or IOR")
            sg = ext["KHR_materials_pbrSpecularGlossiness"]
            diffuse = sg.get("diffuseFactor", [1] * 4)
            spec = [*sg.get("specularFactor", [1] * 3), sg.get("glossinessFactor", 1)]
            fields.update(
                shadingModel="SpecGloss",
                baseColor=diffuse,
                specularParams=spec,
                baseColorTexture=self.texture(sg.get("diffuseTexture"), "Srgb", diffuse),
                specularTexture=self.texture(sg.get("specularGlossinessTexture"), "Srgb", spec),
            )
        elif "KHR_materials_specular" in ext:
            self.specGloss(fields, pbr, ext["KHR_materials_specular"])
        else:
            fields.update(
                baseColorTexture=self.texture(pbr.baseColorTexture, "Srgb", base),
                specularTexture=self.texture(
                    pbr.metallicRoughnessTexture,
                    "Linear",
                    [1, pbr.roughnessFactor, pbr.metallicFactor, 1],
                ),
            )
        if "KHR_materials_transmission" in ext:
            trans = ext["KHR_materials_transmission"]
            fields.update(
                specularTransmission=trans.get("transmissionFactor", 0),
                transmissionColor=base[:3],
                transmissionTexture=self.texture(pbr.baseColorTexture, "Srgb", [*base[:3], 1]),
            )
        if "KHR_materials_diffuse_transmission" in ext:
            trans = ext["KHR_materials_diffuse_transmission"]
            color = trans.get("diffuseTransmissionColorFactor", [1] * 3)
            fields.update(
                diffuseTransmission=trans.get("diffuseTransmissionFactor", 0),
                transmissionColor=color,
                transmissionTexture=self.texture(
                    trans.get("diffuseTransmissionColorTexture"), "Srgb", [*color, 1]
                ),
            )
        supported = {
            "pbrSpecularGlossiness",
            "specular",
            "ior",
            "emissive_strength",
            "volume",
            "transmission",
            "diffuse_transmission",
        }
        for name in ext.keys() - {"KHR_materials_" + key for key in supported}:
            warnings.warn(f"{self.source.name}: unsupported material extension {name}")
        return StandardMaterial.default(m.name or "", **fields)

    def read(self) -> SourceScene:
        scene = SourceScene()
        scene.materials = [self.readMaterial(m) for m in self.doc.materials]
        default = StandardMaterial.default("", specularParams=[0, 1, 1, 1], thinSurface=True)
        for mesh in self.doc.meshes:
            parts = []
            for part in mesh.primitives:
                if part.mode not in (4, None):
                    raise ValueError("Only glTF triangle primitives are supported")
                attrs = part.attributes
                if part.material is not None and not 0 <= part.material < len(scene.materials):
                    raise ValueError(f"Invalid glTF material index {part.material}")
                if (
                    part.material is not None
                    and scene.materials[part.material].normalTexture
                    and attrs.TEXCOORD_0 is None
                ):
                    raise ValueError("A normal-mapped glTF primitive requires TEXCOORD_0")
                positions = self.accessor(attrs.POSITION, "VEC3", (5126,))
                indices = (
                    np.arange(len(positions))
                    if part.indices is None
                    else self.accessor(part.indices, "SCALAR", (5121, 5123, 5125))
                )

                def optional(index, shape):
                    return self.accessor(index, shape, (5126,)) if index is not None else None

                result = primitive(
                    positions,
                    indices,
                    default if part.material is None else scene.materials[part.material],
                    optional(attrs.NORMAL, "VEC3"),
                    optional(attrs.TEXCOORD_0, "VEC2"),
                    optional(attrs.TANGENT, "VEC4"),
                )
                if result is not None:
                    parts.append(result)
            scene.meshes.append(parts)

        visited = set()

        def visit(index, parent):
            if not 0 <= index < len(self.doc.nodes) or index in visited:
                raise ValueError("Cycle in glTF node hierarchy")
            visited.add(index)
            node = self.doc.nodes[index]
            if node.skin is not None:
                raise ValueError(f"Only static glTF meshes are supported: node {index}")
            if node.matrix is not None:
                local = np.array(node.matrix).reshape(4, 4).T
            else:
                local = np.eye(4)
                local[:3, :3] = quatMatrix(node.rotation or (0, 0, 0, 1)) @ np.diag(
                    node.scale or [1] * 3
                )
                local[:3, 3] = node.translation or [0] * 3
            world = parent @ local
            if node.mesh is not None and not 0 <= node.mesh < len(scene.meshes):
                raise ValueError(f"Invalid glTF mesh index {node.mesh}")
            name = (
                node.name
                or (self.doc.meshes[node.mesh].name if node.mesh is not None else None)
                or f"Object{index}"
            )
            if node.mesh is not None:
                scene.instances.append(Instance(name, node.mesh, world))
            if node.camera is not None and scene.camera is None:
                cam = self.doc.cameras[node.camera].perspective
                if cam is None:
                    raise ValueError("Expected a perspective editor camera")
                scene.camera = SourceCamera(
                    world[:3, 3], -world[:3, 2], np.degrees(cam.yfov), cam.znear, cam.zfar
                )
            if "KHR_lights_punctual" in node.extensions:
                ref = node.extensions["KHR_lights_punctual"]["light"]
                src = self.doc.extensions["KHR_lights_punctual"]["lights"][ref]
                spot = src.get("spot", {})
                opening = spot.get("outerConeAngle", np.pi / 4) if src["type"] == "spot" else np.pi
                penumbra = opening - spot.get("innerConeAngle", 0) if src["type"] == "spot" else 0
                scene.lights.append(
                    SourceLight(
                        name,
                        src["type"] == "directional",
                        world[:3, 3],
                        -world[:3, 2],
                        src.get("color", [1] * 3),
                        src.get("intensity", 1),
                        opening,
                        penumbra,
                    )
                )
            for child in node.children:
                visit(child, world)

        if not self.doc.scenes and self.meshOnly:
            scene.instances = [
                Instance(mesh.name or f"Mesh{i}", i, np.eye(4))
                for i, mesh in enumerate(self.doc.meshes)
            ]
            return scene
        if not self.doc.scenes:
            raise ValueError("glTF contains no scene")
        for root in self.doc.scenes[self.doc.scene or 0].nodes:
            visit(root, np.eye(4))
        return scene
