# Using vv

[README](../README.md) · [Building](building.md) · [Contributing](../CONTRIBUTING.md)

## Inputs and command line

Run `vv <meshfile> [<meshfile2> ...]`. At least one file is required. Shell globs such as `vv /data/case/*.vtk` open each matching file.

| Input                     | Recognition and scope                                                                                                                       |
| ------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------- |
| Legacy VTK (`.vtk`)       | Recognized by its header; reads datasets including PolyData and unstructured grids, with all attribute blocks.                              |
| VTK XML PolyData (`.vtp`) | Recognized by `<VTKFile` in the header; the reader supports PolyData, not arbitrary VTK XML datasets such as `.vtu`.                        |
| VTKHDF (`.vtkhdf`)        | Requires the extension and an HDF5 signature; supports static meshes and temporal playback when the installed VTK reader supports the file. |
| XDMF (`.xdmf`, `.xmf`)    | Requires a lowercase extension; reads static topology/geometry and node/cell attributes backed by HDF5, including temporal collections.     |
| Mesh JSON                 | Recognized by content; mesh objects contain `vertices` and `indices`, directly, in an array, or under `surface`/`surfaces`.                 |
| EnSite DIF XML            | Recognized by `xml` and `DIF` in the header; reads volumes and vertex maps.                                                                 |
| CARTO mesh                | Recognized by `#TriangulatedMeshVersion2.0` in the header.                                                                                  |
| [Reader extensions](extensions.md#add-a-reader) | Open otherwise unrecognized files by suffix. The optional PyVista reader supports OBJ and PLY. |
| FreeSurfer surface        | Requires `.pial`, `.surf` or `.white`; reads binary triangular surfaces.                                                                    |
| LS-DYNA keyword mesh      | Recognized by `*KEYWORD` in the header; reads tetrahedral mesh parts and follows `*INCLUDE` files.                                          |
| STL (`.stl`)              | Requires the extension, case-insensitively; reads ASCII and binary surfaces.                                                                |
| NIfTI (`.nii`, `.nii.gz`) | Requires the extension, case-insensitively; reads single-component 3D volumes, placed by their sform or qform. An integer image with no scaling and at most 256 distinct nonzero values is a label map: each label becomes a named surface. Other volumes, such as CT, have no surfaces. Both open the [slice views](#volumes-and-slice-views). |

Use `-` once to read standard input, for example:

```sh
vv - < mesh.vtk
```

Stdin is copied to a temporary file before loading. Only content-recognized formats work this way: legacy VTK, VTK XML PolyData, mesh JSON, DIF XML, CARTO and LS-DYNA. Formats requiring a filename extension must be opened by path. For formats referencing other files, use a real input path so relative references resolve from its directory. Temporary files are removed after loading; failed reads or writes abort loading.

| Option                   | Effect                                                                                                                |
| ------------------------ | --------------------------------------------------------------------------------------------------------------------- |
| `-o`, `--overlay`        | Show all files together in one view. Parts of multipart files and parts with shared names show their file names, including folders when needed. NIfTI inputs imply this option. |
| `-e`, `--explode`        | Show [fields side by side](#several-fields-at-once), up to 16 per page. `-s` and `--split` do the same.               |
| `-a`, `--annotate`       | Open the [annotation tools](#labels) for one file without playback.                                                   |
| `-C`, `--common-cat-lut` | Assign matching category values the same palette position across fields.                                              |
| `-r`, `--range min,max`  | Set the initial color range for every continuous field; bounds must be finite and `min < max`, e.g. `--range -80,40`. |
| `-v`, `--version`        | Print the version and build date, then exit.                                                                          |
| `-h`, `--help`           | Print the command-line reference, then exit.                                                                          |

## Extensions

Open the command palette with **Ctrl+K** (**Cmd+K** on macOS) and choose **Manage extensions…** to install from a folder or Git URL, or to remove an extension. Readers open matching files automatically. Run transforms from the command palette and confirm the result to see it in the current window, or use `vv extension run NAME INPUT OUTPUT.vtk` to write it directly. See [mesh extensions](extensions.md) for examples, the executable interface and building with a coding agent. To open a mesh named `extension`, pass `./extension`.

## Updates

Release packages check GitHub in the background on launch, at most once every 24 hours. Open the command palette with **Ctrl+K** (**Cmd+K** on macOS). Toggle **Check for updates automatically** to change that preference, or select **Check for updates** at any time. A check sends no mesh data.

When a background check finds a release, a download icon appears at the top right of the view. Click it to download the update or choose **Later**. A manual check opens the same menu when an update is available. While downloading, click the **×** to cancel. The next viewer launch or `vv update` installs the verified package before reading any input. A failed update leaves the previous version available or reports where to recover it.

Run `vv update` from a terminal to check and install immediately. To open a mesh named `update`, pass `./update`.

Updates require `curl`, network access and write permission beside the package. vv selects the Linux x86_64 AppImage or bare binary, the macOS Apple Silicon `lib/vv` bundle or the Windows x86_64 portable launcher. Keep the launcher at the same path until the next start. vv verifies the package against the SHA-256 digest published with the release. Tar archives also require `tar`. If you installed vv from source or a package manager, update it the same way.

## Comparing files and fields

Each file opens in its own pane, laid out in an adaptive grid. All panes share a camera, preserving relative positions for meshes in a common coordinate frame. Colored letter badges identify files consistently in panes, Layers and probe cards.

A pane shows its own file's fields with its own pager and legend, so one file can show `potential` while the one beside it shows `dispersion`. A field of the same name and point/cell association in several files is one field: it shares its color range, colormap or palette and clip window wherever it shows.

Keys, the Color panel and the command palette act on the active pane: the one you last clicked, paged or opened a menu on. Among several panes its pager carries an accent outline.

### Several fields at once

A pane starts on one field, stepped with its pager, plus plain geometry. Click the pager's name, or press **F** for the active pane, to open the field list. Every field has a box: checking it adds a tile for that field and unchecking it takes the tile off, while the list stays open and the view follows. Clicking a field's name shows that field alone and closes the list. From the keyboard, **Return** shows the highlighted field alone and **Shift+Return** checks or unchecks it. Typing narrows the list, and when several fields match, a first row shows only those.

Press **T** or click the pager’s grid button to see the fields in file order, up to 16 per page. Use the pager arrows or Space to change pages. Press **T** again to show the first field on the current page. Start in this view with `vv -e` or `vv -s`.

When you check a subset of fields, the pager shows the count and the arrows pause. Drag a legend by its name onto another tile to swap them, or click the × after the name to remove the tile. Each pane keeps its own selection. The camera fits the tiles automatically until you move it.

Legends shrink with their tiles. Categorical legends use chips when rows would take too much space; hover a `+N` chip to list hidden categories, or click it to pick one. Small legends expose the field name in a tooltip.

### Linked fields

**Link fields across files**, in a pane's right-click menu and the command palette, makes panes follow each other: showing a field in one pane shows it in every pane whose file has it. Files that carry the same fields start linked, so stepping compares one field across them; files with different fields start independent.

## Fields, ranges, and colors

A pane's pager shows its field, the field's point/cell association and its position in the file's list. Its arrows step fields, including plain geometry; clicking the name opens the [field list](#several-fields-at-once). Single-component arrays are scalar fields; three-component arrays are available as [vector glyphs](#view-controls-and-probing).

Point-data fields interpolate across triangles; cell-data fields stay flat per cell. Fields with 2 to 20 distinct finite values, or one finite value plus NaN, are categorical and use one color per category. Other scalar fields use a continuous colormap.

### Continuous fields

Open **Color** to choose the colormap of the active pane's field, reverse it or adjust its range. Choices are grouped as sequential (rainbow, viridis, magma, inferno, plasma, cividis, turbo), diverging (coolwarm, RdBu) and cyclic (hue wheel, twilight). Rainbow is the default; names containing `phase` start on the hue wheel. Each field keeps its choice until vv exits, you [add a segmentation](#volumes-and-slice-views) or you show an extension result.

Drag a handle on the legend or the Color panel's histogram to change the clip window. Double-click a legend bound, or edit Min/Max in Color, for a numeric value. **Use data range** resets the window. **Outside range** selects endpoint colors (Clamp) or gray for values beyond it. These settings are retained per field, also while another field shows.

Legend bounds round to the range's scale, retaining at least two significant digits for nonzero values. Hovering and editing reveal precise values; typed bounds keep their meaningful digits until dragged or reset.

The initial range comes from a static field's values or, for a time series, up to 16 evenly spaced frames. The sampled temporal range stays fixed during playback but can miss extrema between samples. `--range min,max` overrides that initial range for every continuous field; cyclic data often needs an explicit cycle, e.g. `--range 0,260`.

Every legend edits its field in place: click a continuous legend's gradient or right-click its card to choose or reverse a colormap. Coloring and clip edits apply wherever the field shows, in other panes and tiles.

### Categorical fields

**Default** uses file-provided category colors, or ten colors chosen for the dark view. Legacy VTK colors come from a field's `LOOKUP_TABLE`, which VTK attaches only to the first `SCALARS` block of each point/cell association. Categories index the table directly when all values are whole numbers within it; otherwise entries are assigned in category order. Mesh JSON can provide painter colors.

The Color panel, legend's Palette menu and command palette also offer Tab10, Tab20, Okabe-Ito (colorblind-safe), Set2, Paired and Dark2. A whole-number category takes the palette entry at its value, so it keeps its color in a file missing another category; other categories take entries in order. The entries continue past the palette with lighter, then darker variants.

Click a legend swatch to recolor a category. While annotating, right-click the label and choose **Change color…**. You can enter a hex color or restore the palette color. Editing a finite category creates **Custom**, which overlays your choices on the current palette. Switching palettes retains Custom. Editing another category starts a new Custom over the palette then shown. Choices apply wherever the field shows and last as long as those for [continuous fields](#continuous-fields).

Categorical fields containing NaNs also show a **NaN / No value** swatch in the legend and Color panel. Edit or reset it with the same color menu. Its color is independent of the finite categories and stays unchanged when switching palettes.

Whole numbers normally select palette colors by value. With `--common-cat-lut`, fractional values select colors by position in the sorted list of all category values across fields. Whole numbers keep their usual positions. The shared palette overrides file colors. Each field still lists its own labels.

## View controls and probing

Hover a tool-rail button for its name and shortcut. Unavailable tools are dimmed and explain why in their tooltip.

| Tool          | Action                                                                                      |
| ------------- | ------------------------------------------------------------------------------------------- |
| Layers        | Show or hide files and their parts.                                                         |
| Color         | Edit the active field's [colors and range](#fields-ranges-and-colors).                      |
| Style         | Select Solid, Solid with edges, Wireframe, X-ray or Glass.                                  |
| Probe         | Read field values under the pointer or pin a location.                                      |
| Annotate      | Paint and edit the [labels](#labels) of a categorical field.                                |
| Vector glyphs | Cycle three-component point/cell arrays, then off; each vector is a short oriented segment. |
| Reset view    | Restore the opening camera.                                                                 |
| Save snapshot | Save a PNG of the view, mesh identities and legends, excluding controls.                    |

Only one of Layers, Color and Style opens at a time. Clicking outside the panel and rail closes the panel while preserving the click or drag's normal action. Color edits the field of the active pane while it shows one; among several tiles, use their legends. Vector glyphs require a three-component array.

### Layers and styles

Layers groups each file's parts beneath a chevron. Click an eye to toggle visibility; Alt-click (Option-click on macOS) to isolate that file or part, then repeat to show everything. The context menu also offers **Show only this** and **Show all**. **Add segmentation…** opens a [label map](#volumes-and-slice-views) over what is open.

Style applies to every panel and persists across fields and playback. X-ray blends translucent surfaces in their field or part colors, with an Opacity slider. Glass shows a smooth shell with a bright rim, glossy highlights and open-border outlines; Density controls opacity away from the rim. Each style retains its slider value. Toggling X-ray or Glass again restores the previous opaque style.

### Probe

Enable Probe and hover a mesh to read the active value and cell ID, plus the file/part identity when needed. Point fields interpolate within the cell, categories include their legend swatch, and NaN reads `no value`.

Matching locations produce readings in every pane and tile on view. Matching uses world coordinates within numerical tolerance; each tile reads its own field and cell, not an assumed common cell ID.

Click a mesh to pin its location. A marker and card follow camera, frame and field changes. Clear the pin with the card's close button, an empty-space click or by disabling Probe. Escape closes an open panel before releasing the pin. Hidden meshes hide their probe presentation and restore it when shown. Probe remains enabled while a tool panel is open.

### Command palette

The command palette searches fields, the active field's colormaps or categorical palettes, and viewer commands. Select a result with the arrow keys and Return, or click it. Unavailable commands remain visible with an explanatory tooltip. See [keyboard shortcuts](#keyboard-shortcuts) for opening and dismissing search.

## Labels

Open one file and show a categorical field. Click a label in its legend to select it. You can add or edit labels without entering annotation. Press **B** or click **Annotate** to start in **Rotate** with your selection. With no categorical field in view, vv uses the cell field `label` or creates it with background 0 and labels 1 through 9. **B** or **Esc** leaves annotation and restores the previous view.

### Paint

- Click anywhere on a label row in the active legend, including its color, to select it. The highlighted row shows the current selection. Open **+N** to choose a label that did not fit.
- Keys **1** through **9** select the matching values, even after you reorder the list. The legend marks other labels with any remaining keys in list order. Select 0 by clicking its row.
- Hold **A** or **J** and drag to paint. Release the key to return to the previous tool. Choose **Paint** explicitly for repeated left drags.
- Hold **E** or **K**, choose **Erase**, or right-drag with **Paint** selected to erase. Erasing writes 0 on integer fields, NaN on floating-point fields and an empty string on text fields. A held paint key takes priority over right-drag. Each stroke keeps the value it started with until you release the mouse.
- The preview follows neighboring cells along the surface. A point field takes the points of those cells. Adjust the number of rings with the slider or **+** and **−**. Start a drag off the mesh or hold Shift, Alt or Ctrl to move the camera. Probe pauses while painting or erasing.

**Compare** or **F** opens the field list with the annotated field pinned. **T** cycles through up to three comparisons and back to the annotated field alone. Paint from any tile. The other tiles show the brush preview and white outlines where the painted regions meet.

### Edit labels

- Click **Add label** in the legend. Enter a number and an optional name such as `10 scar`, then press Return. The new label is selected. If you are annotating that field, the tool returns to **Rotate**. The hollow swatch fills in after the first stroke.
- Double-click a label to edit it. While annotating, **F2** edits the selected label. Changing its value rewrites every point or cell with the old value. Entering a value already in use merges the labels when you press Return.
- Right-click a label for **Rename**, **Change color…**, **Change value** or **Merge into…**. Use **Remove** to delete an unused label.
- Drag a label to reorder the list. While annotating, use **Alt+Up** or **Alt+Down** to move the selected label. A sorted list stays sorted when you add or change a value.
- **Undo** reverts up to 50 strokes and label edits, including merges.

### Save labels

- **Save** (Ctrl+S) asks before replacing a single-mesh `.vtk`, `.vtp` or `.vtu` file unless you chose **Don't ask again**. Other inputs, including files opened by reader extensions, prompt for a destination.
- **Save as…** (Ctrl+Shift+S) writes the mesh to `.vtp` for PolyData or `.vtu` for an unstructured grid. vv cannot reopen VTK XML `.vtu` files yet.
- For a transform result, **Save** and **Save as…** default to legacy `.vtk` and include any labels you paint. After saving, **Save** writes to the chosen file.
- Closing vv with unsaved labels asks whether to save (as Save does), discard or cancel.

vv stores names, order and unused labels as strings in field data. For example, `regions.labels` can contain `2=LAA` and `3`. Point and cell arrays sharing a name can use `regions.point.labels` and `regions.cell.labels`. If another field or other metadata occupies a scoped name, vv appends a number such as `regions.cell.labels.1`. Without a list, vv orders numeric values from lowest to highest.

Point and cell text arrays with up to 20 distinct nonempty strings open as labels. An empty string means no value. Saving writes text again. Files shown together share view codes, but each file retains its own label IDs and order on export. If another file has a numeric field with the same name and association, vv shows only the numeric field and leaves the text intact. Explicit label lists can have more than 20 entries.

For a multipart file, annotation and export apply to the first part only. Annotation is unavailable with multiple files or playback. Integer fields with values outside the range from −(2⁵³ − 1) to 2⁵³ − 1 are read-only because undo cannot reliably distinguish adjacent IDs there.

## Volumes and slice views

Opening a NIfTI file adds axial, coronal and sagittal slice views beside the 3-D view, which then shows every file together, as with `--overlay`, plus the three grayscale planes.

The first intensity volume is shown in grayscale; further intensity volumes are ignored. Label maps are drawn over it in their surfaces' colors, resampled onto its voxel grid when theirs differs. Without an intensity volume, the first label map's grid is used on black. Parts open in saturated colors there, so they stand out from the gray volume. Views follow the radiological convention for RAS world coordinates, with patient left on screen right, so a file whose header mislabels its orientation shows flipped.

Opening `segmentation.nii.gz` or `segmentation.nii` without an intensity volume also opens `volume.nii.gz`, or else `volume.nii`, from the same directory. Text around the word carries over, so `p1_segmentation.nii` pairs with `p1_volume.nii`.

A CSV file with the label map's name, such as `segmentation.csv` for `segmentation.nii.gz`, names and colors its labels. Its header names the columns: `label` holds the voxel value, and `name` and the `red`, `green` and `blue` components from 0 to 255 are optional. Other columns are ignored.

```csv
label,name,red,green,blue
1,Left atrium,230,60,60
2,Aorta,,,
```

To add a label map to an open window, choose **Add segmentation…** in Layers. vv finds its CSV file the same way and shows every open file in one view. Without slice views open, it also looks for the volume. Save unsaved labels or extension results first. Adding a label map shows every part again and returns fields to their default colors and ranges. The crosshair and gray window stay. If vv can no longer read the current frame of a time series, it says so and changes nothing.

| Input in a slice view                       | Action                                                              |
| ------------------------------------------- | ------------------------------------------------------------------- |
| Click                                       | Move the crosshair; the other views follow.                         |
| Drag                                        | Move the image when zoomed in, otherwise the crosshair.             |
| Shift+drag                                  | Move the crosshair at any zoom.                                     |
| Mouse wheel, slider, Up / Down              | Change slice; Page Up / Page Down step by 10.                       |
| Two-finger scroll on a trackpad             | Move the image when zoomed in, otherwise change slice.              |
| Shift+two-finger scroll                     | Change slice at any zoom.                                           |
| Pinch, Ctrl+scroll; Command+scroll on macOS | Zoom at the pointer. **+** and **-** zoom at the center.            |
| Two-finger double-tap on macOS              | Zoom in at the pointer, or fit the slice again.                     |
| Zoom readout, **0**                         | Fit the slice to the view.                                          |
| Double-click or the corner button           | Enlarge the view; repeat or press **Esc** to show every view again. |
| Middle drag                                 | Move the image when zoomed in.                                      |
| Right drag                                  | Window (horizontal) and level (vertical).                           |

A zoomed view follows the crosshair when another view moves it out of sight. Changing slice leaves the zoomed area in place. Pinch also zooms the 3-D view. Trackpad scrolling moves the image where the system reports it separately from a mouse wheel, as macOS and Wayland do; elsewhere it changes slice.

**M** switches labels between outlines and translucent filled masks. Where label maps overlap, the last one is on top. Hiding a label in Layers also hides it in the slice views and uncovers the labels beneath it, and **R** resets their zoom and pan with the 3-D camera.

## Time series

Temporal VTKHDF and XDMF inputs add a playback bar under the panes with frame stepping, play/pause, a seekable timeline, speed from 1× to 12× and Loop. Without Loop, playback stops at the final frame. A time series opened alone has its pager in the bar; beside other files, every pane keeps its own pager, so the series can play in one pane while a static file shows another field next to it. Space changes meaning when the playback bar is present, as shown below.

Frames read only the fields the series' pane shows. Only the first temporal file plays.

Pin a probe on the time series to trace the field of the pinned tile at that location across frames. The trace fills incrementally, coarse to fine, while the camera and playback remain responsive. It uses the legend's range and restarts when the field or point changes. Color ranges remain stable using the [sampling rules](#continuous-fields).

## Keyboard shortcuts

Letter keys below do not require Shift. Shortcuts apply to the viewer; focused editors and search lists handle their own input.

| Key                               | Action and context                                                                                                |
| --------------------------------- | ----------------------------------------------------------------------------------------------------------------- |
| Space                             | Next field or grid page, or play/pause during playback.                                                           |
| Shift+Space                       | Next field or grid page, including during playback.                                                               |
| Ctrl+Space; Option+Space on macOS | Previous field or grid page.                                                                                      |
| F                                 | Open the active pane's field list.                                                                                |
| T                                 | Toggle the grid of fields, or cycle comparisons while annotating.                                                 |
| Right click on a mesh             | Open the pane’s field menu outside painting and erasing.                                                          |
| Left / Right                      | Previous / next frame in a time series.                                                                           |
| P / B                             | Toggle Probe / Annotate.                                                                                          |
| V                                 | Next vector array, then off.                                                                                      |
| R                                 | Reset the camera.                                                                                                 |
| X / G                             | Toggle X-ray / Glass.                                                                                             |
| S / W                             | Solid / Wireframe.                                                                                                |
| 1 to 9                            | Select a matching value or the indicated shortcut in the annotation legend.                                      |
| A or J / E or K                   | Hold to paint / hold to erase.                                                                                    |
| + or = / - or _                   | Increase / decrease brush rings while annotating.                                                                |
| F2                                | Edit the selected label while annotating.                                                                        |
| Backspace or Delete               | Remove the selected label while annotating if the mesh does not use it.                                          |
| Alt+Up / Alt+Down                 | Move the selected label up / down while annotating.                                                              |
| Ctrl+Z; Command+Z on macOS        | Undo a stroke or a label change.                                                                                  |
| Ctrl+S / Ctrl+Shift+S             | Save in place / to a new file.                                                                                    |
| Ctrl+K; Command+K on macOS        | Toggle the command palette.                                                                                       |
| Up / Down, Return                 | Navigate and select in a field list or command palette.                                                           |
| Escape                            | Dismiss search; otherwise close the open panel, release the probe pin, then stop painting, one step per press.    |
| M                                 | Label outlines or filled masks in the slice views.                                                                |
| Q                                 | Close vv and decide whether to save unsaved labels or extension results.                                          |
