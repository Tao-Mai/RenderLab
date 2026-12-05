from pathlib import Path

import numpy as np
from plyfile import PlyData

from engine.importer.scene import Instance, SourceScene, primitive
from engine.scene import StandardMaterial


def readPly(path: Path) -> SourceScene:
    data = PlyData.read(path)
    vertices = data["vertex"].data
    names = vertices.dtype.names

    def columns(keys):
        return np.column_stack([vertices[key] for key in keys])

    normals = columns(("nx", "ny", "nz")) if "nx" in names else None
    uv = None
    for keys in (("u", "v"), ("s", "t"), ("texture_u", "texture_v")):
        if keys[0] in names:
            uv = columns(keys)
            uv[:, 1] = 1 - uv[:, 1]
            break

    polygons = data["face"]["vertex_indices"]
    sizes = np.fromiter(map(len, polygons), int, len(polygons))
    if np.all(sizes == 3):
        triangles = np.stack(polygons)
    else:
        triangles = [
            (face[0], face[i], face[i + 1]) for face in polygons for i in range(1, len(face) - 1)
        ]
    surface = StandardMaterial.default("")
    part = primitive(columns(("x", "y", "z")), triangles, surface, normals, uv)
    return SourceScene(
        meshes=[[part] if part else []],
        instances=[Instance(path.stem, 0, np.eye(4))],
        materials=[surface],
    )
