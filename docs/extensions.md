# Mesh extensions

A **transform** runs on a mesh already open in vv. A **reader** opens a file that vv does not recognize. Both are external programs. Install only extensions you trust. They run with your file and network permissions, and a reader can start automatically when you open a matching file.

## Install and remove

Open the command palette with **Ctrl+K** (**Cmd+K** on macOS) and choose **Manage extensions…**. Browse to the extension folder or paste a Git URL. If the manifest is inside a repository subdirectory, enter its relative path. Select **Install**. You can close the card while the installation runs and reopen it to check progress.

To uninstall, click **Remove** beside the installed extension and confirm. This deletes the installed copy, including any files added to it. The original source folder and open mesh stay intact. Changes appear in the command palette immediately. Readers apply the next time you open a matching file.

### From the terminal

Pass the directory containing `vv-extension.json`, or run `vv extension install` inside it. vv copies the current files, including uncommitted and ignored files. Use a dedicated extension folder. Git metadata is skipped and symbolic links and special files are rejected. The installed copy works independently of the source directory.

For a Git URL, use `vv extension install REPOSITORY [SUBDIRECTORY]`. vv uses Git on your PATH to clone the default branch over HTTPS or SSH and install the selected directory. Neither installation method runs the extension.

Run `vv extension list` to see installed names and directories. Use `vv extension remove NAME` to uninstall. To update an extension, remove it and install the new version. Set `VV_EXTENSION_DIR` to choose a different installation directory.

## Run a transform

From this checkout, try the [normals example](../examples/normals/normals.py) with [uv](https://docs.astral.sh/uv/) on your PATH. uv prepares an isolated PyVista environment on the first run, which may need network access.

```sh
vv extension install examples/normals
vv surface.json
```

In the viewer, press **Ctrl+K** (**Cmd+K** on macOS) and choose **Run extension: normals**. vv exports the active pane's single mesh, including unsaved labels, as a temporary legacy VTK snapshot. The same transform works on mesh JSON, CARTO `.mesh` and surfaces opened by a reader.

Choose **Show** to color each face by `normal_z`, the signed Z component of its unit normal. A value of +1 points along the mesh's positive Z axis, 0 is perpendicular to it and −1 points along negative Z. The sign follows the face's vertex order. Press **V** to cycle through the full point and face vectors. The example leaves the original shading normals in place. It extracts the boundary of a volume mesh and triangulates surfaces with triangle strips.

Results appear in the current window. Choose **Cancel** to leave the view unchanged. If an output scalar already exists, choose **Keep both** to add the result with the next free suffix, such as `normal_z-2`, or **Replace** to update the existing scalar. vv displays the computed scalar immediately.

The result stays in memory. Save with **Ctrl+S** (**Cmd+S** on macOS) or decide when closing. The first save asks for a destination. Running a transform on a time series pauses playback and uses all fields from the current frame. Accepting the result replaces playback with a static mesh.

From a terminal, supply a new output path. vv keeps both scalars by default. Use `vv extension run --overwrite-scalar NAME INPUT OUTPUT.vtk` to replace the scalar in the output. Use a directory path such as `./examples/normals` to test working files directly, or a bare name for the installed copy.

```sh
vv extension run normals surface.mesh with-normals.vtk
vv with-normals.vtk
```

## Add a reader

The [PyVista reader](../examples/pyvista-reader/read.py) adds OBJ and PLY support. After installing it, open these files as usual.

```sh
vv extension install examples/pyvista-reader
vv surface.obj
```

To distribute a proprietary reader, package a compiled executable and its runtime files alongside a manifest like this one.

```json
{
  "name": "vendor-reader",
  "reads": [".vendor", ".vendor.gz"],
  "command": ["./read-mesh"]
}
```

vv tries its built-in parsers first. If none recognizes a named file, vv matches its suffix against installed readers, ignoring case. Readers receive the original path and can locate sidecar files beside it. They do not appear in the transform menu. If multiple readers match, choose one explicitly with `vv extension run vendor-reader input.vendor converted.vtk`. Reader imports use Save As for annotations.

## Write an extension

Put a regular file named `vv-extension.json` beside the program. Omit `reads` for a transform.

```json
{
  "name": "smooth",
  "command": ["./smooth", "--iterations", "3"]
}
```

Use a name of up to 48 lowercase ASCII letters, digits, underscores or hyphens, starting with a letter. Each command element is one argument. A bare program name is resolved on PATH. Use `./` for executables in the extension directory, such as `./smooth.exe` on Windows.

vv runs the command in that directory without invoking a shell. It appends two absolute paths, the input and a temporary `output.vtk`. Write one legacy VTK dataset there and exit with status zero. On failure, explain the error on standard error and return a nonzero status. Runs time out after 15 minutes. The CLI checks the output header before publishing the file.

For a transform that computes a scalar, declare `"pointScalar": "regions"` or `"cellScalar": "regions"` in the manifest. Use letters, digits, underscores, dots and hyphens, starting with a letter, digit or underscore. Write the result under the name supplied in the `VV_SCALAR_NAME` environment variable and preserve the existing arrays. vv checks for the requested field and prompts after computation, so replacing a field never requires a second run.

Transforms receive a legacy VTK mesh. On the CLI, a transform without a declared scalar can also read an unrecognized input directly. A declared scalar requires a mesh vv can read so it can check existing names.

## Build with a coding agent

Run `vv extension build` in the project whose code you want to reuse. vv starts the installed `claude`, `codex` or `pi` CLI there. If several are on your PATH, choose one when prompted or run `vv extension build codex` directly.

vv sends the extension interface as the first prompt and asks the agent to wait for your requirements. The agent uses its usual account and permissions. For example, ask it to wrap a segmentation function, save one integer region per point and preserve existing fields. Tell it how to locate any external code and models after installation.
