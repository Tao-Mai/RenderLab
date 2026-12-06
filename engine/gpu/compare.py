from dataclasses import dataclass
from enum import Enum
from pathlib import Path

import numpy as np
import slangpy as spy

from engine.gpu.tonemap import ToneMapPass


class CompareMode(Enum):
    Off = "Off"
    Split = "Split"
    Difference = "Difference"
    Error = "Error"


kCompareModeShaderIds: dict[CompareMode, int] = {
    CompareMode.Split: 0,
    CompareMode.Difference: 1,
    CompareMode.Error: 2,
}


class ComparePass:
    """Presents a candidate image against a reference: split view, difference or error heatmap."""

    def __init__(self, device: spy.Device):
        self.device = device
        self.kernel = device.create_compute_kernel(
            device.load_program(str(Path(__file__).with_name("compare.slang")), ["main"])
        )
        self.output: spy.Texture | None = None

    def __call__(
        self,
        encoder: spy.CommandEncoder,
        candidate: spy.Texture,
        reference: spy.Texture,
        mode: CompareMode,
        splitPosition: float,
        errorScale: float,
    ) -> spy.Texture:
        if mode not in kCompareModeShaderIds:
            raise ValueError(f"Unsupported compare mode {mode!r}")

        if (candidate.width, candidate.height) != (reference.width, reference.height):
            raise ValueError(
                f"Cannot compare {candidate.width}x{candidate.height} with {reference.width}x{reference.height}"
            )

        if self.output is None or (self.output.width, self.output.height) != (candidate.width, candidate.height):
            self.output = self.device.create_texture(
                format=spy.Format.rgba32_float,
                width=candidate.width,
                height=candidate.height,
                usage=spy.TextureUsage.unordered_access | spy.TextureUsage.shader_resource,
            )

        self.kernel.dispatch(
            thread_count=(self.output.width, self.output.height, 1),
            command_encoder=encoder,
            candidateImage=candidate,
            referenceImage=reference,
            outputImage=self.output,
            mode=kCompareModeShaderIds[mode],
            splitPosition=splitPosition,
            errorScale=errorScale,
        )

        return self.output


@dataclass(frozen=True)
class ImagePreview:
    pixels: np.ndarray
    reference: np.ndarray | None
    mode: CompareMode
    splitPosition: float
    errorScale: float


class ImagePresenter:
    def __init__(self, device: spy.Device):
        self.device = device
        self._image: tuple[np.ndarray, spy.Texture] | None = None
        self._reference: tuple[np.ndarray, spy.Texture] | None = None
        self._toneMap: ToneMapPass | None = None
        self._compare: ComparePass | None = None

    def clear(self):
        self._image = None
        self._reference = None
        if self._toneMap is not None:
            self._toneMap.output = None
        if self._compare is not None:
            self._compare.output = None

    def render(self, encoder: spy.CommandEncoder, preview: ImagePreview | None) -> spy.Texture | None:
        if preview is None:
            self.clear()
            return None

        self._image = self._upload(preview.pixels, self._image)
        if preview.reference is not None and preview.mode is not CompareMode.Off:
            if self._toneMap is not None:
                self._toneMap.output = None
            if self._compare is None:
                self._compare = ComparePass(self.device)
            self._reference = self._upload(preview.reference, self._reference)
            return self._compare(
                encoder, self._image[1], self._reference[1], preview.mode, preview.splitPosition, preview.errorScale,
            )

        self._reference = None
        if self._compare is not None:
            self._compare.output = None
        if self._toneMap is None:
            self._toneMap = ToneMapPass(self.device)
        return self._toneMap(encoder, self._image[1])

    def _upload(
        self, pixels: np.ndarray, cached: tuple[np.ndarray, spy.Texture] | None
    ) -> tuple[np.ndarray, spy.Texture]:
        if cached is not None and cached[0] is pixels:
            return cached

        data = np.ascontiguousarray(pixels, dtype=np.float32)
        height, width = data.shape[:2]
        if cached is not None and (cached[1].width, cached[1].height) == (width, height):
            texture = cached[1]
            texture.copy_from_numpy(data)
        else:
            texture = self.device.create_texture(
                format=spy.Format.rgba32_float,
                width=width,
                height=height,
                usage=spy.TextureUsage.shader_resource | spy.TextureUsage.copy_destination,
                data=data,
            )
        return pixels, texture
