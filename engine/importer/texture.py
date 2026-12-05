import struct
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path

import numpy as np
import OpenEXR
import slangpy as spy
from PIL import Image

from engine.importer.batch import ImportBatch
from engine.scene import EnvironmentAsset, TextureAsset, TextureBinding, texturePayloadSize


@dataclass
class ImageData:
    pixels: np.ndarray
    format: str
    chromaticities: dict | None = None
    cube: bool | None = None


def linearize(values: np.ndarray) -> np.ndarray:
    return np.where(values <= 0.04045, values / 12.92, ((values + 0.055) / 1.055) ** 2.4)


def rgba(pixels: np.ndarray) -> np.ndarray:
    if pixels.ndim == 2:
        pixels = pixels[:, :, None]
    if pixels.shape[-1] == 4:
        return pixels
    rgb = pixels[..., :3] if pixels.shape[-1] >= 3 else np.repeat(pixels[..., :1], 3, axis=-1)
    alpha = pixels[..., 1:2] if pixels.shape[-1] == 2 else np.ones_like(rgb[..., :1])
    return np.concatenate([rgb, alpha], axis=-1)


def loadImage(path: Path, space: str | None) -> ImageData:
    suffix = path.suffix.lower()
    if suffix == ".exr":
        with OpenEXR.File(str(path), separate_channels=True) as image:
            channels = image.channels()
            names = {name.split(".")[-1]: data.pixels for name, data in channels.items()}
            if len(channels) == 1:
                pixels = next(iter(names.values()))
            else:
                pixels = np.stack([names[key] for key in "RGBA" if key in names], axis=-1)
                if not all(key in names for key in "RGB"):
                    raise ValueError(f"Missing EXR color channels: {path}")
            header = image.header()
            chroma = header.get("chromaticities")
            if chroma is not None:
                chroma = dict(
                    zip(("red", "green", "blue", "white"), np.reshape(chroma, (4, 2)).tolist())
                )
            cube = None if "envmap" not in header else header["envmap"] == OpenEXR.ENVMAP_CUBE
            if len(image.parts) != 1 or pixels.dtype not in (np.float16, np.float32) or space == "Srgb":
                raise ValueError(f"Expected a single linear floating-point EXR image: {path}")
            fmt = "rgba16_float" if pixels.dtype == np.float16 else "rgba32_float"
            return ImageData(rgba(pixels.astype(np.float32)), fmt, chroma, cube)

    if suffix in (".png", ".hdr", ".jpg", ".jpeg", ".bmp", ".tga"):
        pixels = np.asarray(spy.Bitmap(path))
    else:
        with Image.open(path) as image:
            pixels = np.array(image.convert("RGBA") if image.mode in ("P", "CMYK") else image)
    if pixels.ndim == 2:
        pixels = pixels[:, :, None]
    if pixels.dtype == np.uint8:
        space = space or "Srgb"
        channels = pixels.shape[-1]
        pixels = pixels.astype(np.float32) / 255
        if space == "Srgb":
            colorCount = 1 if channels <= 2 else 3
            pixels[..., :colorCount] = linearize(pixels[..., :colorCount])
            pixels = rgba(pixels)
            fmt = "rgba8_unorm_srgb"
        elif channels == 3:
            pixels = rgba(pixels)
            fmt = "rgba8_unorm"
        else:
            fmt = {1: "r8_unorm", 2: "rg8_unorm", 4: "rgba8_unorm"}[channels]
        return ImageData(pixels, fmt)
    if pixels.dtype == np.uint16:
        space = space or "Srgb"
        pixels = rgba(pixels.astype(np.float32) / 65535)
        if space == "Srgb":
            pixels[..., :3] = linearize(pixels[..., :3])
        return ImageData(pixels, "rgba32_float")
    if pixels.dtype in (np.float32, np.float16) and space != "Srgb":
        return ImageData(rgba(pixels.astype(np.float32)), "rgba32_float")
    raise ValueError(f"Unsupported image precision or color space: {path}")


def encode(pixels: np.ndarray, fmt: str) -> bytes:
    if fmt in ("rgba16_float", "rgba32_float"):
        return pixels.astype("<f2" if fmt == "rgba16_float" else "<f4").tobytes()

    values = pixels.clip(0, 1)
    if spy.get_format_info(spy.Format[fmt]).is_srgb_format():
        rgb = values[..., :3]
        rgb[:] = np.where(rgb <= 0.0031308, rgb * 12.92, 1.055 * rgb ** (1 / 2.4) - 0.055)
    return np.floor(values * 255 + 0.5).astype("u1").tobytes()


def saveTexture(
    batch: ImportBatch,
    path: Path,
    fmt: str,
    cubemap: bool,
    width: int,
    height: int,
    levels: int,
    data: bytes | bytearray,
    chroma: dict | None = None,
) -> str:
    assetId = batch.nextId(TextureAsset, path.stem)
    binary = Path("binary/texture") / (assetId + ".bin")
    batch.output(binary).write_bytes(data)

    return batch.save(
        TextureAsset(
            id=assetId,
            format=fmt,
            cubemap=cubemap,
            width=width,
            height=height,
            mipLevels=levels,
            binary=binary.as_posix(),
            chromaticities=chroma,
            path=batch.sourcePath(path),
        )
    )


def saveMipChain(
    batch: ImportBatch, path: Path, image: ImageData, faces: list[np.ndarray], cubemap: bool = False
) -> str:
    height, width = faces[0].shape[:2]
    levels = max(height, width).bit_length()
    data = bytearray()
    for level in range(levels):
        for pixels in faces:
            data.extend(encode(pixels, image.format))
        if level + 1 < levels:
            size = (max(1, width >> (level + 1)), max(1, height >> (level + 1)))
            faces = [
                np.asarray(spy.Bitmap(np.ascontiguousarray(face)).resample(*size)).reshape(
                    size[1], size[0], face.shape[-1]
                )
                for face in faces
            ]

    return saveTexture(
        batch,
        path,
        image.format,
        cubemap,
        width,
        height,
        levels,
        data,
        image.chromaticities,
    )


kDxgi = {
    71: "bc1_unorm",
    72: "bc1_unorm_srgb",
    74: "bc2_unorm",
    75: "bc2_unorm_srgb",
    77: "bc3_unorm",
    78: "bc3_unorm_srgb",
    80: "bc4_unorm",
    81: "bc4_snorm",
    83: "bc5_unorm",
    84: "bc5_snorm",
    95: "bc6h_ufloat",
    96: "bc6h_sfloat",
    98: "bc7_unorm",
    99: "bc7_unorm_srgb",
}
kFourCC = {
    b"DXT1": 71,
    b"DXT2": 74,
    b"DXT3": 74,
    b"DXT4": 77,
    b"DXT5": 77,
    b"ATI1": 80,
    b"BC4U": 80,
    b"BC4S": 81,
    b"ATI2": 83,
    b"BC5U": 83,
    b"BC5S": 84,
}


def importDds(batch: ImportBatch, path: Path, space: str | None) -> str:
    with path.open("rb") as file:
        header = file.read(128)
        if len(header) != 128 or header[:4] != b"DDS " or struct.unpack_from("<I", header, 4)[0] != 124:
            raise ValueError(f"Invalid DDS header: {path}")
        height, width, _, depth, levels = struct.unpack_from("<5I", header, 12)
        caps = struct.unpack_from("<I", header, 112)[0]
        fourCC = header[84:88]
        if fourCC == b"DX10":
            dxgi, dimension, misc, layers, _ = struct.unpack("<5I", file.read(20))
            if dimension != 3 or layers != 1 or misc & 4:
                raise ValueError(f"Expected a single 2D DDS texture: {path}")
        else:
            dxgi = kFourCC.get(fourCC)
        if dxgi not in kDxgi or caps & 0x200200 or depth > 1:
            raise ValueError(f"Unsupported DDS format or layout: {path}")
        data = file.read()

    fmt = kDxgi[dxgi]
    if space == "Srgb" and fmt in ("bc1_unorm", "bc2_unorm", "bc3_unorm", "bc7_unorm"):
        fmt += "_srgb"
    elif space == "Linear" and fmt.endswith("_srgb"):
        fmt = fmt[:-5]

    levels = levels or 1
    if min(width, height) == 0 or levels > max(width, height).bit_length():
        raise ValueError(f"Invalid DDS dimensions: {path}")
    size = texturePayloadSize(spy.Format[fmt], width, height, levels)
    if len(data) != size:
        raise ValueError(f"Invalid DDS payload length: {path}")
    return saveTexture(batch, path, fmt, False, width, height, levels, data)


def importTexture(
    batch: ImportBatch,
    path: Path,
    space: str | None = None,
    factor: Sequence[float] = (1, 1, 1, 1),
) -> str:
    path = path.resolve()
    key = path, space, tuple(factor)
    if key in batch.textureCache:
        return batch.textureCache[key]

    if path.suffix.lower() == ".dds" and all(x == 1 for x in factor):
        assetId = importDds(batch, path, space)
    else:
        image = loadImage(path, space)
        if any(x != 1 for x in factor):
            image.pixels = rgba(image.pixels) * np.asarray(factor, dtype=np.float32)
            image.format = "rgba16_float"
        assetId = saveMipChain(batch, path, image, [image.pixels], False)

    batch.textureCache[key] = assetId
    return assetId


def binding(textureId: str, sampler: str = "linearRepeat") -> TextureBinding:
    return TextureBinding(textureId=textureId, samplerId=sampler)


def latLongFaces(pixels: np.ndarray, side: int):
    height, width = pixels.shape[:2]
    axis = 2 * (np.arange(side, dtype=np.float32) + 0.5) / side - 1
    u, v = np.meshgrid(axis, axis)
    one = np.ones_like(u)
    directions = (
        (one, -v, -u),
        (-one, -v, u),
        (u, one, v),
        (u, -one, -v),
        (u, -v, one),
        (-u, -v, -one),
    )

    for x, y, z in directions:
        longitude = np.arctan2(x, -z)
        latitude = np.arccos(y / np.sqrt(1 + u * u + v * v))
        sx = (longitude / (2 * np.pi) + 0.5) * width - 0.5
        sy = (latitude / np.pi * height - 0.5).clip(0, height - 1)
        ix, iy = np.floor(sx).astype(int), np.floor(sy).astype(int)
        tx, ty = (sx - ix)[..., None], (sy - iy)[..., None]

        top = pixels[iy, ix % width] * (1 - tx) + pixels[iy, (ix + 1) % width] * tx
        bottomY = np.minimum(iy + 1, height - 1)
        bottom = pixels[bottomY, ix % width] * (1 - tx) + pixels[bottomY, (ix + 1) % width] * tx
        yield (top * (1 - ty) + bottom * ty).astype(np.float32)


def importEnvironment(batch: ImportBatch, path: Path, space: str | None = None) -> str:
    image = loadImage(path, space)
    height, width, channels = image.pixels.shape
    if channels < 3:
        raise ValueError(f"Environment map requires RGB channels: {path}")
    pixels = rgba(image.pixels)

    if width == height * 2 and image.cube is not True:
        faces = list(latLongFaces(pixels, max(1, height // 2)))
    elif height == width * 6 and path.suffix.lower() == ".exr" and image.cube is not False:
        faces = [
            face[::-1] if i in (2, 3) else face[:, ::-1]
            for i, face in enumerate(pixels.reshape(6, width, width, 4))
        ]
    else:
        raise ValueError(f"Expected a 2:1 panorama or 1:6 OpenEXR cubemap: {path}")

    texture = saveMipChain(batch, path, image, faces, True)
    return batch.save(
        EnvironmentAsset(
            id=batch.nextId(EnvironmentAsset, path.stem),
            radiance=binding(texture, "linearClamp"),
        )
    )
