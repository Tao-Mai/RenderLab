from pathlib import Path

from engine.importer.batch import ImportBatch
from engine.importer.formats.assimp import readAssimp
from engine.importer.formats.gltf import GltfImport
from engine.importer.formats.pbrt import PbrtImport
from engine.importer.formats.ply import readPly
from engine.importer.formats.pyscene import readPyscene
from engine.importer.scene import SourceScene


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
