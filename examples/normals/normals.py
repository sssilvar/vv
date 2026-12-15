# /// script
# requires-python = ">=3.10"
# dependencies = ["pyvista>=0.47"]
# ///

import argparse
import os
from pathlib import Path

import numpy as np
import pyvista as pv


def add_vectors(data: pv.DataSetAttributes, vectors: np.ndarray) -> None:
    """Keep existing fields and leave the mesh's shading normals untouched."""
    name = "Normals"
    suffix = 2
    while name in data:
        if np.array_equal(data[name], vectors):
            return
        name = f"Normals-{suffix}"
        suffix += 1
    data.set_array(vectors, name)


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Compute normals and color faces by their Z component."
    )
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()

    try:
        mesh = pv.read(args.input)
        if not isinstance(mesh, pv.PolyData):
            mesh = mesh.extract_surface(
                pass_pointid=False, pass_cellid=False, algorithm=None
            )
        if mesh.n_strips:
            mesh = mesh.triangulate(pass_verts=True, pass_lines=True)
        if not mesh.n_faces:
            parser.error("Normals require a surface with polygons or triangle strips.")

        # Use just the polygons so VTK cannot reuse stale normals or average in lines.
        surface = pv.PolyData()
        surface.SetPoints(mesh.GetPoints())
        surface.SetPolys(mesh.GetPolys())
        normals = surface.compute_normals(consistent_normals=False)
        faces = normals.cell_data["Normals"]
        # VTK orders vertex and line cells before polygons. They have no surface normal.
        offset = mesh.n_verts + mesh.n_lines
        if offset:
            faces = np.pad(faces, ((offset, 0), (0, 0)))
        z = faces[:, 2].copy()
        z[:offset] = np.nan
        mesh.cell_data[os.getenv("VV_SCALAR_NAME", "normal_z")] = z
        add_vectors(mesh.cell_data, faces)
        add_vectors(mesh.point_data, normals.point_data["Normals"])
        mesh.save(args.output)
    except (OSError, RuntimeError, TypeError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
