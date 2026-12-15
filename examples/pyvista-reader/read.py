# /// script
# requires-python = ">=3.10"
# dependencies = ["pyvista>=0.47"]
# ///

import argparse
from pathlib import Path

import pyvista as pv


def main() -> None:
    parser = argparse.ArgumentParser(description="Read an OBJ or PLY surface for vv.")
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        mesh = pv.read(args.input)
        if not isinstance(mesh, pv.PolyData) or not mesh.n_points:
            parser.error("Expected a nonempty surface mesh.")
        mesh.save(args.output)
    except (OSError, RuntimeError, TypeError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
