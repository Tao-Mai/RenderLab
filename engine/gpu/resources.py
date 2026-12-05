import numpy as np
import slangpy as spy

from engine.scene import (
    AlphaMode,
    AssetStore,
    SamplerAsset,
    SceneAssets,
    ShadingModel,
    StandardMaterial,
    TextureAsset,
    TextureBinding,
)


kInvalidTextureIndex = 0xFFFFFFFF

# Values defined by StandardMaterialData.slang.
kShadingModelIds = {ShadingModel.MetalRough: 0, ShadingModel.SpecGloss: 1}
kAlphaModeIds = {AlphaMode.Opaque: 0, AlphaMode.Mask: 1}


def uploadArray(
    device: spy.Device,
    data: np.ndarray,
    label: str = "",
    usage: spy.BufferUsage = spy.BufferUsage.shader_resource,
) -> spy.Buffer:
    packed = np.ascontiguousarray(data)
    return device.create_buffer(
        data=packed.view(np.uint8),
        struct_size=packed.strides[0],
        usage=usage,
        label=label,
    )


def structuredBufferCursor(
    device: spy.Device, field: spy.ReflectionCursor, elementCount: int
) -> spy.BufferCursor:
    element = field.type_layout.element_type_layout
    buffer = device.create_buffer(
        resource_type_layout=field,
        element_count=max(1, elementCount),
        usage=spy.BufferUsage.shader_resource,
        label=element.name,
    )

    return spy.BufferCursor(element, buffer, False)


def uploadTexture(
    device: spy.Device, encoder: spy.CommandEncoder, store: AssetStore, desc: TextureAsset
) -> spy.Texture:
    data = np.frombuffer(store.readTexture(desc), dtype=np.uint8)
    fmt = desc.spyFormat
    info = spy.get_format_info(fmt)

    texture = device.create_texture(
        type=spy.TextureType.texture_cube if desc.cubemap else spy.TextureType.texture_2d,
        format=fmt,
        width=desc.width,
        height=desc.height,
        mip_count=desc.mipLevels,
        usage=spy.TextureUsage.shader_resource | spy.TextureUsage.copy_destination,
        label=desc.id,
    )

    offset = 0
    for level in range(texture.mip_count):
        layout = texture.get_subresource_layout(level, row_alignment=1)
        width, height, _ = layout.size
        size = layout.size_in_bytes
        for face in range(texture.layer_count):
            pixels = data[offset : offset + size]

            if not info.is_compressed:
                dtype = {"rgba16_float": np.float16, "rgba32_float": np.float32}.get(
                    desc.format, np.uint8
                )
                shape = (
                    (height, width) if info.channel_count == 1 else (height, width, info.channel_count)
                )
                pixels = pixels.view(dtype).reshape(shape)

            encoder.upload_texture_data(texture, face, level, pixels)
            offset += size

    return texture


def createColorSampler(device: spy.Device, desc: SamplerAsset) -> spy.Sampler:
    return device.create_sampler(
        min_filter=spy.TextureFilteringMode[desc.minFilter],
        mag_filter=spy.TextureFilteringMode[desc.magFilter],
        mip_filter=spy.TextureFilteringMode[desc.mipFilter],
        address_u=spy.TextureAddressingMode[desc.addressU],
        address_v=spy.TextureAddressingMode[desc.addressV],
        address_w=spy.TextureAddressingMode[desc.addressW],
        min_lod=desc.minLod,
        max_lod=desc.maxLod if desc.maxLod is not None else np.finfo(np.float32).max,
        mip_lod_bias=desc.mipLodBias,
        max_anisotropy=desc.maxAnisotropy,
        border_color=desc.borderColor,
    )


def writeMaterialParameters(
    target: spy.BufferElementCursor, material: StandardMaterial, textures: dict[str, TextureAsset]
):
    target.shadingModel = kShadingModelIds[material.shadingModel]
    target.baseColor = material.baseColor
    target.specularParams = material.specularParams
    target.emissiveColor = material.emissiveColor
    target.emissiveFactor = material.emissiveFactor

    target.transmissionColor = material.transmissionColor
    target.diffuseTransmission = material.diffuseTransmission
    target.specularTransmission = material.specularTransmission
    target.indexOfRefraction = material.indexOfRefraction
    target.doubleSided = int(
        material.doubleSided or material.diffuseTransmission > 0 or material.specularTransmission > 0
    )
    target.thinSurface = int(material.thinSurface)

    normal = material.normalTexture
    normalFormat = textures[normal.textureId].format if normal else None
    target.normalEncoding = {"bc5_unorm": 1, "bc5_snorm": 2}.get(normalFormat, 0)
    target.normalScale = material.normalScale
    target.alphaMode = kAlphaModeIds[material.alphaMode]
    target.alphaCutoff = material.alphaCutoff


class MaterialTable:
    def __init__(
        self,
        device: spy.Device,
        encoder: spy.CommandEncoder,
        field: spy.ReflectionCursor,
        store: AssetStore,
        scene: SceneAssets,
    ):
        textures = {
            "white": (0, uploadTexture(device, encoder, store, store.get(TextureAsset, "white")))
        }
        samplers = {
            "linearRepeat": (
                0,
                createColorSampler(device, store.get(SamplerAsset, "linearRepeat")),
            )
        }

        def writeTextureRef(target: spy.BufferElementCursor, binding: TextureBinding | None):
            if binding is None:
                target.textureIndex = kInvalidTextureIndex
                target.samplerIndex = 0
                return

            image = binding.textureId
            sampler = binding.samplerId
            if image not in textures:
                textures[image] = (
                    len(textures),
                    uploadTexture(device, encoder, store, store.get(TextureAsset, image)),
                )
            if sampler not in samplers:
                samplers[sampler] = (
                    len(samplers),
                    createColorSampler(device, store.get(SamplerAsset, sampler)),
                )

            target.textureIndex = textures[image][0]
            target.samplerIndex = samplers[sampler][0]

        self.indices = {}
        cursor = structuredBufferCursor(device, field.materialData, len(scene.materials))
        for index, material in enumerate(scene.materials.values()):
            self.indices[material.id] = index
            target = cursor[index]
            writeMaterialParameters(target, material, scene.textures)

            writeTextureRef(target.baseColorTexture, material.baseColorTexture)
            writeTextureRef(target.specularTexture, material.specularTexture)
            writeTextureRef(target.emissiveTexture, material.emissiveTexture)
            writeTextureRef(target.normalTexture, material.normalTexture)
            writeTextureRef(target.transmissionTexture, material.transmissionTexture)

        cursor.apply()
        self.cursor = cursor
        self.buffer = cursor.resource
        self.textures = [texture for _, texture in textures.values()]
        self.samplers = [sampler for _, sampler in samplers.values()]

    def bind(self, field: spy.ShaderCursor, reflection: spy.ReflectionCursor):
        field.materialData = self.buffer
        for name, values in (("materialTextures", self.textures), ("materialSamplers", self.samplers)):
            count = reflection[name].type_layout.type.element_count
            if len(values) > count:
                raise ValueError(f"{name} requires {len(values)} descriptors, available {count}")

            field[name] = values + [values[0]] * (count - len(values))

    def updateMaterial(self, device: spy.Device, material: StandardMaterial) -> spy.Buffer:
        surface = self.cursor[self.indices[material.id]]
        surface.baseColor = material.baseColor
        surface.specularParams = material.specularParams
        surface.indexOfRefraction = material.indexOfRefraction
        # Publish a new buffer so any snapshot parameter block retains its pre-edit data.
        self.buffer = device.create_buffer(
            data=self.cursor.to_numpy(),
            struct_size=self.cursor.element_stride,
            usage=spy.BufferUsage.shader_resource,
        )
        return self.buffer
