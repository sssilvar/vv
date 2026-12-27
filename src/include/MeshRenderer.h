#pragma once
#include "MeshLoading.h"
#include "ScalarVizUtils.h"
#include "SurfaceStyle.h"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtkActor.h>
#include <vtkDataSet.h>
#include <vtkDataSetMapper.h>
#include <vtkLookupTable.h>
#include <vtkRenderWindow.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkRenderer.h>
#include <vtkSmartPointer.h>

class vtkCallbackCommand;
class vtkCamera;
class vtkCellPicker;
class vtkStaticCellLocator;
class vtkFeatureEdges;
class vtkImageSlice;
class vtkPolyData;
class vtkPolyDataNormals;

struct RendererContext {
  vtkSmartPointer<vtkRenderWindow> window;
  std::vector<vtkSmartPointer<vtkActor>> actors; // a tile's, one per mesh of its pane
};

struct PartVisibilityChange {
  size_t part; // index into the meshes given to setup
  bool visible;
};

// A scalar field of the scene and how every tile showing it draws it. Files that carry
// a field of the same name and association share it, with its range and colors.
struct SceneField {
  ScalarField field;
  ScalarAnalysis analysis;
  double globalRange[2] = {0.0, 1.0};
  double clipRange[2] = {0.0, 1.0};
  vtkSmartPointer<vtkLookupTable> lut;
};

// The fields a pane shows at once, at most.
constexpr size_t kMaxTiles = 16;

// One viewport of a pane: the pane's meshes colored by one field, or by their part colors.
struct Tile {
  vtkSmartPointer<vtkRenderer> renderer;
  size_t pane = 0;
  size_t firstActor = 0;       // its actors follow in context.actors, one per pane mesh
  std::optional<size_t> field; // index into the scene's fields while shown
  bool shown = false;
  double viewport[4] = {0.0, 0.0, 1.0, 1.0};
};

// A file's share of the window: a tile per field it shows, in a grid that leaves each the
// most room, or one tile of plain geometry. Its tiles are a fixed pool.
struct Pane {
  std::vector<size_t> meshes; // indices into the meshes given to setup
  std::vector<size_t> fields; // the scene fields its meshes carry, in the scene's order
  std::vector<size_t> shown;  // of fields, in the order they were chosen; none is geometry
  size_t firstTile = 0;       // its tiles follow in the renderer's tiles
  size_t tileCount = 0;
  double viewport[4] = {0.0, 0.0, 1.0, 1.0};
};

// What the window's overlays take from the panes, in logical pixels.
struct LayoutMetrics {
  double pixelRatio = 1.0; // window pixels per logical pixel
  int bottomInset = 0;     // under every pane, for a bar along the window's bottom
  int pagerStrip = 0;      // under the tiles of a pane that shows several, for its pager
};

// A categorical field's legend row: its label and color.
struct ProbeCategory {
  std::string label;
  std::array<double, 3> rgb{};
};

// The mesh cell under a point of the window and the probed field's value there.
struct ProbeHit {
  size_t tile = 0;
  size_t mesh = 0; // index into the meshes given to setup
  vtkIdType cell = -1;
  std::string field;                     // empty when no field is probed on this mesh
  double value = 0.0;                    // NaN where the field has no value
  std::optional<ProbeCategory> category; // a categorical field's row for value
  CellPoint at;                          // the hit inside the cell, to read it again later
  std::array<double, 3> position{};      // the hit in world coordinates
};

// Draws the meshes in panes, one per group (file), laid out in an adaptive grid under a
// single camera. Each pane shows its own fields.
class MeshRenderer {
public:
  MeshRenderer();
  ~MeshRenderer();
  void setRenderContext(vtkRenderWindow* externalWindow,
                        vtkRenderWindowInteractor* externalInteractor);
  // Each pane opens on the requested field if present, otherwise its first field.
  // commonCatLut shares the palette order across fields, keeping their own labels.
  void setup(const std::vector<vtkSmartPointer<vtkDataSet>>& meshes,
             const std::vector<MeshGroup>& groups,
             const std::vector<std::array<double, 3>>& colorsHex,
             const ScalarField& initialField = {},
             bool commonCatLut = false);
  // A volume's slice planes, drawn with the meshes in every tile; bounds widen what the
  // camera frames. Call after setup; does not render.
  void addImagePlanes(const std::vector<vtkSmartPointer<vtkImageSlice>>& planes,
                      const std::array<double, 6>& bounds);

  const std::vector<SceneField>& fields() const {
    return fields_;
  }
  const std::vector<Pane>& panes() const {
    return panes_;
  }
  const std::vector<Tile>& tiles() const {
    return tiles_;
  }
  std::optional<size_t> findField(const ScalarField& field) const;

  // Every setter below lays out or recolors what changed, then renders.
  // The scene fields the pane shows, a tile each in this order, or plain geometry for
  // none. Fields the pane does not carry, repeats and those past kMaxTiles are left out.
  void showFields(size_t pane, const std::vector<size_t>& requested);
  // While linked, showing fields in one pane shows those of them each other pane carries
  // there too, and plain geometry in every pane.
  void setFieldsLinked(bool linked) {
    linked_ = linked;
  }
  bool fieldsLinked() const {
    return linked_;
  }
  // Lays the panes out again without rendering.
  void setLayoutMetrics(const LayoutMetrics& metrics);
  // The pane at display point (x, y), in pixels from the window's bottom-left.
  std::optional<size_t> paneAt(double x, double y) const;

  // The clip window of a continuous field, inside its full range.
  bool setClipRange(size_t field, double minValue, double maxValue);
  // A field's full range, which its clip window then spans: a range fixed across a time
  // series or pinned by the user rather than the loaded values'.
  bool setFieldRange(size_t field, double minValue, double maxValue);
  bool setColormap(size_t field, std::string_view id, bool reversed);
  // How a continuous field draws values outside its clip window.
  bool setOutOfRange(size_t field, OutOfRange outside);
  // The palette of this id for a categorical field, or its custom colors again for
  // kCustomPaletteId.
  bool setCategoryPalette(size_t field, std::string_view id);
  // Recolor one category, which makes the field's colors custom; std::nullopt gives it its
  // palette color back (see recolorCategory). NaN changes the separate missing-value color.
  bool
  setCategoryColor(size_t field, double value, const std::optional<std::array<double, 3>>& rgb);
  // The field's histogram over its full range (see computeScalarHistogram).
  std::vector<size_t> fieldHistogram(size_t field, size_t bins) const;
  // Analyze a field again after its values changed, keeping its colormap, palette and
  // labels.
  void reanalyzeField(size_t field);
  // A field's categories in the legend's order, which make it categorical; it is analyzed
  // again, so call this after changing its values too.
  void setLabels(size_t field, std::vector<Label> labels);
  // Swap a changed label list with the undo record. All changed tuples were written
  // with one value. Restore them on undo. The caller renders after updating the outline.
  void editLabels(size_t field,
                  std::optional<std::vector<Label>>& labels,
                  const TupleChanges& changes,
                  bool undo);
  // A field an array added to the meshes since setup holds, with these labels: its index.
  // The panes that carry it can show it.
  size_t addField(const ScalarField& field, std::vector<Label> labels);
  // Lines drawn over the first pane's meshes in each of its tiles but those showing field,
  // such as the borders of the regions painted in that field; null removes them. The
  // caller may change the lines in place; the next render draws them. Does not render.
  void setOutline(vtkPolyData* lines, std::optional<size_t> field = {});
  // Draw again after the specified mesh's data changed (e.g. a new playback frame),
  // keeping every color range.
  void refreshAfterDataChange(size_t mesh);

  // How every mesh is drawn in every tile; kept for meshes set up later.
  void setSurfaceLook(const SurfaceLook& look);
  const SurfaceLook& getSurfaceLook() const {
    return surfaceLook_;
  }
  bool setPartVisible(size_t partIndex, bool visible);
  // Validate the whole batch before applying it; render once after all actors agree.
  bool setPartsVisible(const std::vector<PartVisibilityChange>& changes);

  // Draw a short line glyph per cell (or per point) tangent to the surface, one
  // for each tuple of a 3-component array, on every mesh that has it. Empty name
  // removes the glyphs.
  bool setVectorGlyphs(const std::string& name, FieldAssociation association);

  // Lay out again, then re-frame unless the camera moved since vv last framed it; the
  // first fit can run before the widget is laid out.
  void refitCameraIfUntouched();
  bool cameraTouched() const;
  // Back to the opening view: looking down -Z with +Y up, every mesh framed.
  void resetCamera();
  // Move the camera toward (factor > 1) or away from its focal point; renders.
  void dolly(double factor);

  // The mesh cell at display point (x, y), in pixels from the window's bottom-left,
  // with the value there of the field its tile shows. std::nullopt off every mesh.
  // Picks without rendering.
  std::optional<ProbeHit> probe(double x, double y);
  // What probe reads at a hit it gave before, from the meshes as they are now (a later
  // frame or another field). std::nullopt for a mesh or tile it does not show.
  std::optional<ProbeHit> probeAgain(const ProbeHit& hit) const;
  // Read each shown tile at the same world position, preserving its own field and cell.
  // Equal cell IDs in different files do not establish correspondence.
  std::vector<ProbeHit> matchingProbes(const ProbeHit& hit);
  // Markers at matching hits; std::nullopt removes them. Renders.
  void setPinMarker(const std::optional<ProbeHit>& hit);
  // Where a hit probe gave shows now, in display pixels from the window's bottom-left;
  // std::nullopt when it lies behind the camera or its tile is not shown.
  std::optional<std::array<double, 2>> displayPosition(const ProbeHit& hit) const;

  RendererContext context;

  vtkRenderer* getRenderer() const {
    return tiles_.empty() ? nullptr : tiles_.front().renderer.Get();
  }
  vtkDataSet* getPrimaryMesh() const {
    return sceneMeshes.empty() ? nullptr : sceneMeshes.front();
  }

private:
  struct ActorSlot {
    size_t mesh = 0; // index into the meshes given to setup
    size_t tile = 0;
  };
  // Glass's stages for one mesh, made with the scene; they run only while Glass shows.
  struct GlassStages {
    vtkSmartPointer<vtkDataSet> mesh;
    vtkSmartPointer<vtkPolyDataNormals> normals; // smooth shading; polydata without strips
    vtkSmartPointer<vtkFeatureEdges> borders;    // open borders; polydata only
  };
  struct PinMarker {
    size_t actor = 0;
    vtkSmartPointer<vtkActor> marker;
  };

  void analyze(SceneField& field) const; // its categories and range
  void buildTables(const SceneField* changed = nullptr);
  void mapField(size_t field);
  void buildTiles(const std::vector<std::array<double, 3>>& colorsHex);
  void frameScene();
  // The panes' grid, their tiles and the field every shown tile draws.
  void layout();
  void colorTile(size_t tile);
  // Shows the outline in the first pane's shown tiles of other fields while its mesh shows.
  void updateOutline();
  void colorActor(size_t actor);
  bool recolor(size_t field); // after its table or range changed; renders
  bool retable(size_t field); // after its colormap or category colors changed; renders
  void render();
  void applySurfaceLook(); // to every actor and tile, without rendering
  // After the scene's actors exist and before applySurfaceLook.
  void buildGlassStages();
  void applyGlass(size_t actorIndex, bool on);
  // Fills hit's field, value and category from data, the mesh the actor draws.
  void readProbedField(ProbeHit& hit, size_t actorIndex, vtkDataSet* data) const;
  void updatePinMarkers();

  std::vector<vtkSmartPointer<vtkDataSet>> sceneMeshes;
  std::vector<SceneField> fields_;
  std::shared_ptr<const std::vector<double>> commonValues_;
  std::vector<Pane> panes_;
  std::vector<Tile> tiles_;
  std::vector<vtkSmartPointer<vtkDataSetMapper>> mappers; // parallel to context.actors
  std::vector<ActorSlot> actorSlots_;                     // parallel to context.actors
  // Clears the whole window before the tiles draw, so a cell no tile covers keeps
  // nothing an earlier layout drew there.
  vtkSmartPointer<vtkRenderer> background_;
  vtkSmartPointer<vtkCamera> camera_; // shared by every tile
  vtkSmartPointer<vtkRenderWindowInteractor> interactor;
  LayoutMetrics metrics_;
  bool linked_ = false;
  SurfaceLook surfaceLook_;
  std::vector<GlassStages> glassStages_; // by mesh index
  // Parallel to context.actors; null where the mesh has no borders stage.
  std::vector<vtkSmartPointer<vtkActor>> outlines_;
  vtkSmartPointer<vtkCellPicker> probePicker_;
  std::vector<vtkSmartPointer<vtkStaticCellLocator>> probeLocators_;
  std::vector<PinMarker> pinMarkers_;
  vtkSmartPointer<vtkPolyData> outlineLines_;
  std::optional<size_t> outlined_; // the field whose tiles go without the outline
  // A dark casing under a bright line, so the outline reads on every color of a map: a
  // pair for each of the first pane's tiles, made when an outline is first set.
  std::vector<std::array<vtkSmartPointer<vtkActor>, 2>> outline_;
  std::optional<ProbeHit> markerHit_;
  double sceneBounds_[6] = {0.0, 1.0, 0.0, 1.0, 0.0, 1.0};
  vtkSmartPointer<vtkCallbackCommand> clipCb_;
  vtkMTimeType fittedCameraMTime_ = 0;
  std::vector<std::pair<vtkRenderer*, vtkSmartPointer<vtkActor>>> glyphActors_;
};
