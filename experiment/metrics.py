from dataclasses import asdict, dataclass
import math

import numpy as np


kTinyEnergy = 1e-12


@dataclass(frozen=True)
class ImageMetrics:
    """Linear HDR RGB error. PSNR is infinite for a match and undefined for a differing zero-peak reference."""

    rmse: float
    relativeRmse: float
    psnr: float | None
    bias: float


def computeMetrics(candidate: np.ndarray, reference: np.ndarray) -> ImageMetrics:
    candidateRgb = candidate[..., :3]
    referenceRgb = reference[..., :3]
    if candidateRgb.shape != referenceRgb.shape:
        raise ValueError(f"Image shapes differ: {candidateRgb.shape} and {referenceRgb.shape}")

    for name, rgb in (("candidate", candidateRgb), ("reference", referenceRgb)):
        invalid = np.count_nonzero(~np.isfinite(rgb).all(axis=-1))
        if invalid:
            raise ValueError(f"The {name} image has {invalid} pixels with non-finite RGB values")

    difference = np.subtract(candidateRgb, referenceRgb, dtype=np.float64)
    bias = float(np.mean(difference))
    np.square(difference, out=difference)
    mse = float(np.mean(difference))
    np.square(referenceRgb, out=difference, dtype=np.float64)
    referenceEnergy = float(np.mean(difference))
    peak = float(referenceRgb.max())
    psnr = None
    if mse == 0.0:
        psnr = math.inf
    elif peak > 0.0:
        psnr = 10.0 * math.log10(peak * peak / mse)

    return ImageMetrics(
        rmse=math.sqrt(mse),
        relativeRmse=math.sqrt(mse / max(referenceEnergy, kTinyEnergy)),
        psnr=psnr,
        bias=bias,
    )


def evaluateImage(candidate: np.ndarray, reference: np.ndarray | None) -> dict[str, float | None]:
    if reference is None:
        raise ValueError("Image metrics require a reference image")
    return asdict(computeMetrics(candidate, reference))
