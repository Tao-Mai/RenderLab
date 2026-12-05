import argparse
import math
from pathlib import Path

from engine.common import kDefaultConfig
from engine.config import EngineConfig
from engine.importer import ImportBatch, importEnvironment, importTexture, readScene, saveScene


def positive(value: str) -> float:
    number = float(value)
    if not math.isfinite(number) or number <= 0:
        raise argparse.ArgumentTypeError("expected a finite positive number")
    return number


def main():
    parser = argparse.ArgumentParser(description="Import source files into the RenderLab asset store")
    parser.add_argument("--config", type=Path, default=kDefaultConfig)
    commands = parser.add_subparsers(dest="kind", required=True)
    for kind in ("texture", "environmentmap", "mesh", "scene"):
        command = commands.add_parser(kind)
        command.add_argument("source", type=Path)
        if kind in ("texture", "environmentmap"):
            command.add_argument("--color-space", choices=("auto", "linear", "srgb"), default="auto")
        else:
            command.add_argument("--id")
            sizes = command.add_mutually_exclusive_group()
            sizes.add_argument("--scale", type=positive, default=1.0)
            if kind == "mesh":
                sizes.add_argument("--longest-side", type=positive)
            else:
                command.add_argument(
                    "--kind",
                    dest="sceneKind",
                    choices=("environment", "model-preview"),
                    default="environment",
                )
    args = parser.parse_args()
    config = EngineConfig.load(args.config)
    source = args.source.resolve(strict=True)

    with ImportBatch(config.assetRoot) as batch:
        if args.kind in ("texture", "environmentmap"):
            space = {"auto": None, "linear": "Linear", "srgb": "Srgb"}[args.color_space]
            importer = importTexture if args.kind == "texture" else importEnvironment
            result = importer(batch, source, space)
        else:
            sceneKind = None
            if args.kind == "scene":
                sceneKind = "Environment" if args.sceneKind == "environment" else "ModelPreview"
            result = saveScene(
                batch,
                source,
                readScene(batch, source, meshOnly=args.kind == "mesh"),
                args.id or source.stem,
                args.scale,
                sceneKind,
                getattr(args, "longest_side", None),
            )

    print(f"Imported {args.kind}: {result}")


if __name__ == "__main__":
    main()
