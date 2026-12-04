from pathlib import Path

from importer.batch import ImportBatch
from importer.formats.assimp import readAssimp
from importer.formats.gltf import GltfImport
from importer.formats.pbrt import PbrtImport
from importer.formats.ply import readPly
from importer.formats.pyscene import readPyscene
from importer.scene import SourceScene


def readScene(batch: ImportBatch, path: Path, meshOnly: bool = False) -> SourceScene:
    suffix = path.suffix.lower()
    if suffix == ".ply":
        return readPly(path)
    if suffix in (".gltf", ".glb"):
        return GltfImport(batch, path, meshOnly).read()
    if suffix == ".pbrt":
        return PbrtImport(batch).read(path)
    if suffix == ".pyscene":
        return readPyscene(batch, path, readScene)
    return readAssimp(batch, path)
