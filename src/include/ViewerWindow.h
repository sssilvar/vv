#pragma once

#include "Labels.h"
#include "MeshLoading.h"
#include "MeshRenderer.h"
#include "ScalarVizUtils.h"

#include <QColor>
#include <QElapsedTimer>
#include <QMainWindow>
#include <QPointF>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

class BrushBar;
class KeyHints;
struct LabelCheck;
class ColorBarWidget;
class ColorPanel;
class ColorControl;
class CommandPalette;
class Menu;
class LayersPanel;
struct LayerVisibilityChange;
class Notice;
enum class NoticeKind;
class StylePanel;
class PlaybackBar;
class PanelLabel;
class RegionBorders;
class ProbeCard;
class ScalarPager;
class SliceView;
class VolumeScene;
class ToolRail;
struct MenuItem;
struct SearchItem;
class QAction;
class QActionGroup;
class QCloseEvent;
class QCursor;
class QPoint;
class QTimer;
class QToolButton;
class QVTKOpenGLNativeWidget;
class TemporalSource;
struct UpdateButton;

struct ViewerOptions {
  // Pinned color range: overrides the data/sampled range for every continuous
  // field, so a wavefront keeps the same colors across frames and files.
  std::optional<std::array<double, 2>> fixedRange;
  // Show the first page of fields side by side in each file.
  bool explode = false;
  bool annotate = false;
  bool commonCatLut = false;
};

bool writeMesh(vtkDataSet* mesh, const QString& format, const QString& path);

class QWidget;
class vtkDataArray;
class vtkGenericOpenGLRenderWindow;
class QMouseEvent;

// Main application window: owns the VTK viewport, the overlay widgets (tool
// rail, layers, color and style panels, each pane's pager and legends, probe
// cards, playback and brush bars) and all viewer state.
class ViewerWindow : public QMainWindow {
  Q_OBJECT
public:
  ViewerWindow(MeshLoadResult loadResult, const ViewerOptions& options, QWidget* parent = nullptr);
  ~ViewerWindow() override;
  UpdateButton updateButton();

  // A transform needs a single mesh in the active pane.
  vtkDataSet* activeMesh() const;
  vtkSmartPointer<vtkDataSet> extensionInput();
  void applyResult(vtkDataSet* mesh, const ScalarField& field, const QString& name);
  // The notices at the top of the view.
  Notice& notice() {
    return *notice_;
  }

protected:
  // Asks to save, discard or keep unsaved labels and extension results.
  void closeEvent(QCloseEvent* event) override;

private:
  friend class ViewerTests;
  ViewerWindow(MeshLoadResult loadResult,
               const ViewerOptions& options,
               const vtkSmartPointer<vtkGenericOpenGLRenderWindow>& renderWindow,
               QWidget* parent);

  void setupWindowTitle();
  void buildViewport(vtkGenericOpenGLRenderWindow* renderWindow);
  void colorParts();        // those that have no color yet
  void buildSliceViews();   // the column beside the 3-D view
  void refreshSliceViews(); // and the 3-D view's planes
  // One slice view over the others and most of the 3-D view, or all of them again for null.
  void enlargeSliceView(SliceView* view);
  void chooseSegmentation();
  void addSegmentation(const QString& path); // over every file in one pane
  // Around a change to the loaded files: the first drops what refers to them, the second
  // shows them again, from the same camera once the user has moved it. The first changes
  // nothing and returns false when playback cannot read its file again.
  bool clearPanes();
  void rebuildPanes(const ScalarField& field);
  void syncPaintable(); // the Annotate tool
  void setupPanes(const ScalarField& field = {});
  ScalarPager* makePager(std::optional<size_t> capsule);
  ColorBarWidget* makeLegend(size_t tile);
  void connectColors(ColorControl* control, std::optional<size_t> tile);
  void fillLayersPanel();
  void changeVisibility(const std::vector<LayerVisibilityChange>& changes);
  void buildRail();
  void setupPlayback();
  // The current frame with the fields playback does not stream; null when it cannot be read.
  vtkSmartPointer<vtkDataSet> readWholeFrame();

  // Selection survives leaving annotation. Only an active tool can start a stroke.
  struct LabelSelection {
    size_t field = 0;
    double value = 0.0;
  };
  struct LabelEdit {
    size_t field = 0;
    TupleChanges values;                      // what the edit overwrote
    std::optional<std::vector<Label>> labels; // previous list, only if changed
    bool wasClean = false;                    // undoing this edit returns to the saved state
  };
  // One file without playback. Only its first part can be annotated and exported.
  bool paintable() const;
  bool labelsEditable(size_t field) const;
  vtkDataArray* labelArray(size_t field) const;
  // What text typed for a label would do; entry -1 is a new label.
  LabelCheck
  checkLabel(size_t field, int entry, const QString& text, Label* parsed = nullptr) const;
  // Takes text typed for a label: adds it, renames it, moves its cells to another value
  // or merges it into the label that has that value.
  void typeLabel(size_t field, int entry, const QString& text);
  // One undo step. Most strokes only change tuples, not the label list.
  void changeLabels(size_t field,
                    std::optional<std::vector<Label>> labels,
                    TupleChanges values = {},
                    const QString& message = {});
  void moveLabel(size_t field, int from, int to);
  void mergeLabel(size_t field, double from, double into);
  void removeLabel(size_t field, double value); // one the mesh lacks
  void showLabelMenu(size_t tile, int entry, const QRect& row);
  std::optional<LabelSelection> firstLabel(size_t field) const;
  void selectLabel(size_t field, int entry);
  bool annotating() const {
    return beforeAnnotation_.has_value();
  }
  ColorBarWidget* annotationLegend() const;
  void beginAnnotation(size_t field);
  void endAnnotation();
  void toggleBrush();
  void undoLabels();
  void syncEditActions();
  void cycleComparisons();
  bool painting() const;
  std::optional<double> brushValue(Qt::MouseButton button) const;
  bool updateTool(); // true when a preview change already rendered the scene
  void updateBorders();
  void syncBrush(); // the cursor, bar, keys, outline and legends after a mode change or edit
  // A pointer event over the view while annotating; true when a stroke took it, so
  // the camera does not also react.
  bool handleBrushPointer(QMouseEvent* event);
  std::vector<vtkIdType> brushCells(const QPointF& pos); // of the first mesh; none off it
  void paintCells(const std::vector<vtkIdType>& ids);
  void endStroke();                            // onto the undo stack
  bool updateBrushPreview(const QPointF& pos); // faded overlay of cells a click would hit
  bool refreshBrushPreview();                  // at the pointer, after the label or brush changed
  bool clearBrushPreview();
  void setBrushRings(int rings);
  enum class SaveMode { InPlace, NewFile };
  // InPlace replaces the opened file, or asks for a file when vv cannot write it back;
  // false when canceled or not written.
  bool saveMesh(SaveMode mode);
  QString inPlacePath() const; // empty when the opened file cannot be written back

  std::optional<size_t> paneAt(const QPointF& pos) const; // pos in vtkWidget_
  void setActivePane(size_t pane); // the one Space, the Color panel and the palette act on
  // The pane's next field, or previous for -1, plain geometry among them, wrapping; a
  // pane showing several fields keeps them.
  void stepPane(size_t pane, int step);
  // The scene fields the pane shows, a tile each in this order; none is plain geometry.
  void showFields(size_t pane, const std::vector<size_t>& fields, int page = 0);
  void showPage(size_t pane, int page);
  // Exploded view: every field of the pane as tiles, as many as fit; again, back to one.
  void explode(size_t pane);
  bool exploded(size_t pane) const;
  // The tile's field trades places with that of the pane's tile at pos in vtkWidget_.
  void moveTile(size_t tile, const QPoint& pos);
  void showPaneMenu(size_t pane, const QPoint& globalPos); // among several files
  // After the tiles changed what they show: the frames' arrays, legends, pagers, the
  // Color panel, the overlays' layout, the probe and the trace.
  void panesChanged();
  void fieldChanged(size_t field); // after its colors changed, wherever it shows
  void syncPager(size_t pane);
  void syncLegend(size_t tile);
  void syncLayoutMetrics(); // what the bars and pagers take from the panes
  void streamShownFields(); // a time series reads only the arrays its tiles show
  // Where the first field the pane shows is among its fields; -1 for plain geometry.
  static int shownPosition(const Pane& pane);
  SearchItem fieldItem(size_t pane, int position) const; // as the pager and lists show it
  void openFieldList(size_t pane);
  void togglePalette();
  std::vector<MenuItem> paletteItems(); // fields, colormaps or palettes, and commands
  // The field the Color panel and the palette's colors edit: the active pane's, while
  // it shows one field.
  std::optional<size_t> colorField() const;
  void chooseColormap(size_t field, const std::string& id, bool reversed);
  void clipField(size_t field, double lo, double hi);
  void chooseCategoryPalette(size_t field, const QString& id); // a PaletteOption id
  void changeCategoryColor(size_t field, int entry, const std::optional<QColor>& color);
  void showClipRange(size_t field); // on its legends and the Color panel
  void syncVectors();
  void cycleVectorField();
  void syncColorPanel();   // enables the Color tool for a field, showing its colors
  void updateColorRange(); // the panel's range and histogram, from the loaded data
  void setSurfaceLook(const SurfaceLook& look); // on the meshes and the Style panel

  QCursor sceneCursor() const;           // over the view when the brush is idle
  void requestProbe(const QPointF& pos); // reads under pos on the next event-loop turn
  void refreshProbe(); // reads again where the card shows, after the view or data changed
  void hideProbe();
  void showProbe();
  void pinProbe(const QPointF& pos); // the mesh point there, or unpins over empty space
  void unpin();
  // The field the pinned point's trace follows: the one its tile shows, on the time series.
  std::optional<size_t> tracedField() const;
  void restartTrace(); // the pinned point's trace of the field shown, from scratch
  void readTrace();    // a few more frames of it, once per event-loop turn
  void showTrace();    // on the playback bar, with its label
  QString meshSource(size_t mesh) const; // file or part name for the card, if several

  void syncMinimumSize(); // of the 3-D view, for the playback bar and an open panel
  void layoutOverlays();
  void layoutPanes(); // each pane's label and pager, each tile's legend
  void stackOverlays();
  void onViewportResize();
  void saveSnapshot();
  void showFrame(int step);
  void playOrPause(bool playing); // the frame clock, and the bar's play button to match
  void applyPlayTimerInterval();
  void restartPlayClock();

  MeshLoadResult load_;
  ViewerOptions options_;
  std::optional<size_t> resultMesh_;
  QAction* save_ = nullptr;
  QAction* saveAs_ = nullptr;
  std::vector<std::array<double, 3>> partColors_;

  MeshRenderer renderer_;
  QVTKOpenGLNativeWidget* vtkWidget_ = nullptr;
  LayersPanel* layersPanel_ = nullptr;
  ColorPanel* colorPanel_ = nullptr;
  StylePanel* stylePanel_ = nullptr;
  ToolRail* rail_ = nullptr;
  QAction* layersAction_ = nullptr;
  QAction* colorAction_ = nullptr;
  QAction* styleAction_ = nullptr;
  QAction* probeAction_ = nullptr;
  QAction* brushAction_ = nullptr;   // opens annotation for a single file without playback
  QAction* fieldsAction_ = nullptr;  // opens the active pane's field list
  QAction* explodeAction_ = nullptr; // the active pane's fields all at once, and back to one
  QAction* linkAction_ = nullptr;    // among several files: panes follow each other's field
  QActionGroup* panels_ = nullptr;   // Layers, Color and Style: one open at a time
  CommandPalette* palette_ = nullptr;
  std::vector<ProbeCard*> probeCards_;
  Notice* notice_ = nullptr;
  QToolButton* updateButton_ = nullptr;
  QTimer* probeTimer_ = nullptr;
  QPointF probePos_;            // in vtkWidget_, where the last probe was asked for
  std::optional<ProbeHit> pin_; // where a click pinned the probe, while Probe is on
  SurfaceStyle styleBeforeSeeThrough_ = SurfaceStyle::Solid; // what X and G return to
  QAction* vectorsAction_ = nullptr;

  // A file's overlays; the renderer holds what its pane shows.
  struct PaneUi {
    ScalarPager* pager = nullptr; // null without a field to page through
    PanelLabel* label = nullptr;  // among several files
    int page = 0;                 // one-based in a multi-page exploded view, otherwise zero
  };
  std::vector<PaneUi> paneUi_;           // parallel to the renderer's panes
  std::vector<ColorBarWidget*> legends_; // parallel to the renderer's tiles
  size_t activePane_ = 0;
  Menu* menu_ = nullptr;                  // every menu over the view, the field list included
  std::vector<ScalarField> vectorFields_; // 3-component arrays, drawn as glyphs
  int activeVectorIdx_ = -1;

  // Volumes: the slice views beside the 3-D view.
  std::unique_ptr<VolumeScene> volumeScene_;
  std::vector<SliceView*> sliceViews_;
  SliceView* enlarged_ = nullptr;
  QAction* fillAction_ = nullptr; // filled labels rather than outlines

  // Temporal (playable) support: when a time-series file is loaded, the color
  // range is fixed across the whole animation (sampled once per scalar) so the
  // colormap stays stable while frames advance.
  std::shared_ptr<TemporalSource> temporal_;
  std::set<size_t> temporalFields_;
  std::set<size_t> sampledFields_;     // whose range the series' frames have fixed
  std::vector<std::string> streamed_;  // the arrays frames bring now
  PlaybackBar* playbackBar_ = nullptr; // a playable time series
  QTimer* playTimer_ = nullptr;
  ProbeTrace trace_;                       // the pinned point's value per frame
  std::optional<size_t> traced_;           // the field trace_ holds
  vtkSmartPointer<vtkDataSet> traceFrame_; // frames the trace reads, apart from the one shown
  QTimer* traceTimer_ = nullptr;
  QElapsedTimer playClock_;
  int playAnchorStep_ = 0;
  int currentPlaybackStep_ = 0;

  std::optional<LabelSelection> selection_;
  std::optional<std::vector<size_t>> beforeAnnotation_; // original fields while annotating
  std::vector<LabelEdit> undo_;
  std::optional<double> strokeValue_; // fixed at press, even when a held tool changes
  TupleChanges stroke_;               // what the stroke in progress overwrote
  int brushRings_ = 3;
  BrushBar* brushBar_ = nullptr;
  KeyHints* keyHints_ = nullptr;
  std::vector<QAction*> brushKeys_; // live while annotating
  QAction* undoKey_ = nullptr;
  vtkSmartPointer<class vtkActor> previewActor_; // faded hover overlay of the brush footprint
  std::pair<size_t, vtkMTimeType> borderSource_;
  std::unique_ptr<RegionBorders> regionBorders_; // found when an outline is first needed
};
