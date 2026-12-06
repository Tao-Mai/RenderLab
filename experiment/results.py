from dataclasses import asdict, dataclass, field
from datetime import datetime
import math
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from typing import Any
from uuid import uuid4

import numpy as np
from pydantic import BaseModel

from engine.common import kProjectRoot, readJson, writeJson
from experiment.definition import ExperimentContext, ExperimentDefinition


kExperimentRoot = kProjectRoot / "results"
kPreviewGamma = 2.2
kGitQueryTimeoutSeconds = 2


@dataclass(frozen=True)
class Checkpoint:
    frames: int
    gpuSeconds: float
    work: int
    unit: str
    metrics: dict[str, float | None]


@dataclass
class StageResult:
    name: str
    reference: str | None
    metadata: dict[str, Any]
    setupSeconds: float
    checkpoints: list[Checkpoint] = field(default_factory=list)
    pixels: np.ndarray | None = None


@dataclass
class ExperimentResult:
    name: str
    pipelineId: str
    metadata: dict[str, Any]
    stages: dict[str, StageResult] = field(default_factory=dict)


def _gitRevision() -> dict[str, str | bool | None]:
    try:
        commit = subprocess.run(
            ["git", "rev-parse", "HEAD"], cwd=kProjectRoot, capture_output=True, text=True,
            timeout=kGitQueryTimeoutSeconds,
        )
        status = subprocess.run(
            ["git", "status", "--porcelain"], cwd=kProjectRoot, capture_output=True, text=True,
            timeout=kGitQueryTimeoutSeconds,
        )
    except (OSError, subprocess.TimeoutExpired):
        return {"commit": None, "dirty": None}
    return {
        "commit": commit.stdout.strip() if commit.returncode == 0 else None,
        "dirty": bool(status.stdout) if status.returncode == 0 else None,
    }


def createExperimentResult(
    context: ExperimentContext,
    pipelineId: str,
    definition: ExperimentDefinition[Any, Any],
    settings: BaseModel,
) -> ExperimentResult:
    return ExperimentResult(
        definition.name,
        pipelineId,
        {
            "settings": settings.model_dump(mode="json"),
            "scene": context.scene.id,
            "layer": context.scene.layer.id if context.scene.layer else "",
            "camera": context.camera.model_dump(mode="json"),
            "resolution": list(context.extent),
            "adapter": context.device.info.adapter_name,
            "revision": _gitRevision(),
        },
    )


def writeExr(path: Path, pixels: np.ndarray):
    import OpenEXR

    rgb = np.ascontiguousarray(pixels[..., :3], dtype=np.float32)
    header = {"compression": OpenEXR.ZIP_COMPRESSION, "type": OpenEXR.scanlineimage}
    OpenEXR.File(header, {"RGB": rgb}).write(str(path))


def writePreview(path: Path, pixels: np.ndarray):
    from PIL import Image

    rgb = np.nan_to_num(pixels[..., :3], nan=0.0, posinf=np.finfo(np.float32).max, neginf=0.0)
    rgb = np.maximum(rgb, 0.0)
    toneMapped = np.clip(rgb / (1.0 + rgb), 0.0, 1.0) ** (1.0 / kPreviewGamma)
    Image.fromarray((toneMapped * 255.0 + 0.5).astype(np.uint8)).save(path)


def saveExperiment(result: ExperimentResult) -> Path:
    """Publish a complete export under a unique directory."""
    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    kExperimentRoot.mkdir(parents=True, exist_ok=True)
    directory = kExperimentRoot / f"{timestamp}_{uuid4().hex}"
    with TemporaryDirectory(dir=kExperimentRoot) as staging:
        output = Path(staging) / "output"
        output.mkdir()
        stages = []
        for index, stage in enumerate(result.stages.values(), 1):
            pixels = stage.pixels
            if pixels is None:
                raise ValueError(f"Stage {stage.name!r} has no rendered image")

            name = f"stage_{index:02d}"
            writeExr(output / f"{name}.exr", pixels)
            writePreview(output / f"{name}.png", pixels)

            checkpoints = []
            for checkpoint in stage.checkpoints:
                entry = asdict(checkpoint)
                entry["metrics"] = {
                    key: value if value is not None and math.isfinite(value) else None
                    for key, value in checkpoint.metrics.items()
                }
                checkpoints.append(entry)

            stages.append({
                "name": stage.name,
                "reference": stage.reference,
                "metadata": stage.metadata,
                "setupSeconds": stage.setupSeconds,
                "resolution": [pixels.shape[1], pixels.shape[0]],
                "image": f"{name}.exr",
                "checkpoints": checkpoints,
            })

        writeJson(output / "report.json", {
            **result.metadata, "experiment": result.name, "pipeline": result.pipelineId, "stages": stages,
        })
        output.rename(directory)
    return directory


def loadExperiment(directory: Path) -> ExperimentResult:
    import OpenEXR

    directory = directory.resolve()
    report = readJson(directory / "report.json")
    name = report.pop("experiment")
    pipelineId = report.pop("pipeline")
    stages = report.pop("stages")
    result = ExperimentResult(name, pipelineId, report)
    for entry in stages:
        image = (directory / entry["image"]).resolve()
        if image.parent != directory or image.suffix != ".exr":
            raise ValueError(f"Invalid image path in experiment report: {entry['image']!r}")
        with OpenEXR.File(str(image)) as file:
            rgb = file.channels()["RGB"].pixels
            pixels = np.ones((*rgb.shape[:2], 4), dtype=np.float32)
            pixels[..., :3] = rgb
        stage = StageResult(
            entry["name"], entry["reference"], entry["metadata"], entry["setupSeconds"],
            [Checkpoint(**checkpoint) for checkpoint in entry["checkpoints"]], pixels,
        )
        result.stages[stage.name] = stage
    return result
