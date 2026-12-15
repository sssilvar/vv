"""Exercise the real PyVista transform through vv on one synthetic face."""

import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np
import pyvista as pv


def main() -> None:
    with TemporaryDirectory() as directory:
        source = Path(directory) / "triangle.vtk"
        output = Path(directory) / "result.vtk"
        mesh = pv.Triangle()
        mesh.cell_data["normal_z"] = [42]
        mesh.save(source)

        subprocess.run(
            [sys.argv[1], "extension", "run", "./examples/normals", source, output],
            check=True,
            timeout=120,
        )
        result = pv.read(output)
        np.testing.assert_array_equal(result.cell_data["normal_z"], [42])
        np.testing.assert_array_equal(result.cell_data["normal_z-2"], [1])
        for data, count in ((result.point_data, 3), (result.cell_data, 1)):
            assert data.active_normals_name is None
            np.testing.assert_array_equal(data["Normals"], [[0, 0, 1]] * count)


if __name__ == "__main__":
    main()
