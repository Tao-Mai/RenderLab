import logging
import os
from itertools import count
from pathlib import Path
from tempfile import TemporaryDirectory, mkdtemp

from engine.common import AssetBase, writeJson
from engine.scene import AssetStore


logger = logging.getLogger(__name__)


class ImportBatch:
    """Publish dependencies first and the referring asset last, without overwriting existing IDs."""

    def __init__(self, root: Path):
        root.mkdir(parents=True, exist_ok=True)
        self.store = AssetStore(root)
        self.temporary = TemporaryDirectory(dir=root)
        self.stage = Path(self.temporary.name)
        self.files = []
        self.textureCache = {}
        self.embeddedSources = {}

    def __enter__(self):
        return self

    def __exit__(self, errorType, error, traceback):
        if errorType is not None:
            self._cleanupFailedImport()
            return

        published: list[Path] = []
        try:
            for relative in self.files:
                destination = self.store.root / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                os.link(self.stage / relative, destination)
                published.append(destination)
        except BaseException:
            for path in reversed(published):
                try:
                    path.unlink(missing_ok=True)
                except OSError as rollbackError:
                    logger.error("Could not remove published asset %s: %s", path, rollbackError)
            self._cleanupFailedImport()
            raise

        self.temporary.cleanup()

    def _cleanupFailedImport(self):
        try:
            self.temporary.cleanup()
        except OSError as error:
            logger.error("Could not clean import staging directory %s: %s", self.stage, error)

    def nextId(self, assetType: type[AssetBase], name: str) -> str:
        folder = assetType.folder
        if (
            not name
            or name.endswith((".", " "))
            or Path(name).is_reserved()
            or any(c in '<>:"/\\|?*' or ord(c) < 32 for c in name)
        ):
            raise ValueError(f"Invalid {folder} ID: {name!r}")

        for index in count():
            value = f"{name}{index}" if index else name
            relative = Path(folder) / (value + ".json")
            if not (
                (self.stage / relative).exists()
                or (self.store.root / relative).exists()
                or self.store.hasBuiltin(assetType, value)
            ):
                return value

    def sourcePath(self, path: Path) -> str:
        path = path.resolve()
        path = self.embeddedSources.get(path, path)
        if path.is_relative_to(self.store.root.parent):
            return Path(os.path.relpath(path, self.store.root)).as_posix()
        return path.as_posix()

    def embeddedImage(self, container: Path, index: int, suffix: str, data: bytes) -> Path:
        # Decode embedded images with the same file readers as external images.
        # Only the original container path is persisted in the asset descriptor.
        path = Path(mkdtemp(dir=self.stage)) / (container.stem + f"_image{index}" + suffix)
        path.write_bytes(data)
        self.embeddedSources[path.resolve()] = container.resolve()
        return path

    def output(self, relative: Path) -> Path:
        path = self.stage / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        self.files.append(relative)
        return path

    def save(self, asset: AssetBase) -> str:
        path = self.output(Path(asset.folder) / (asset.id + ".json"))
        writeJson(path, asset.model_dump(mode="json"))
        return asset.id
