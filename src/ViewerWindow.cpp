#include "ViewerWindow.h"

#include "BrushBar.h"
#include "ColorBarWidget.h"
#include "ColorPanel.h"
#include "CommandPalette.h"
#include "KeyHints.h"
#include "LayersPanel.h"
#include "LucideIcon.h"
#include "Menu.h"
#include "Notice.h"
#include "OutsidePress.h"
#include "OverlayStyle.h"
#include "PanelLabel.h"
#include "PlaybackBar.h"
#include "ProbeCard.h"
#include "Question.h"
#include "RegionBorders.h"
#include "ScalarPager.h"
#include "ScalarVizUtils.h"
#include "SelfUpdate.h"
#include "SliceView.h"
#include "StylePanel.h"
#include "TemporalSource.h"
#include "ToolRail.h"
#include "VolumeScene.h"
#include "mesh_utils.h"

#include <QAbstractScrollArea>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QCursor>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QPushButton>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalBlocker>
#include <QSize>
#include <QStringList>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QVTKOpenGLNativeWidget.h>
#include <QWheelEvent>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vtkActor.h>
#include <vtkCamera.h>
#include <vtkCellData.h>
#include <vtkCellPicker.h>
#include <vtkDataArray.h>
#include <vtkDataSetMapper.h>
#include <vtkDataSetWriter.h>
#include <vtkErrorCode.h>
#include <vtkExtractCells.h>
#include <vtkGenericOpenGLRenderWindow.h>
#include <vtkIdList.h>
#include <vtkIntArray.h>
#include <vtkLookupTable.h>
#include <vtkPointData.h>
#include <vtkPolyData.h>
#include <vtkProperty.h>
#include <vtkRenderer.h>
#include <vtkUnstructuredGrid.h>
#include <vtkXMLPolyDataWriter.h>
#include <vtkXMLUnstructuredGridWriter.h>

namespace {

constexpr int kOverlayMargin = 16;
constexpr int kRailIconSize = 20;
// Between the 3-D view and the slice views, and between slice views.
constexpr int kSliceViewGap = 4;
constexpr int kRailPanelGap = 8;
constexpr int kFacetLegendMargin = 8;
constexpr double kPlaybackBaseFps = 15.0;
constexpr int kOverlayGap = 8;
constexpr size_t kHistogramBins = 48;
// How long the probe trace reads frames in one event-loop turn, so playback and the
// camera stay smooth while it fills.
constexpr std::chrono::milliseconds kTraceBudget{6};

// Centered on the left edge, in the space above a bottom bar.
QRect railGeometry(const QWidget* viewport, const QWidget* rail, const QWidget* barBelow) {
  const QSize size = rail->sizeHint();
  const int bottom = barBelow && !barBelow->isHidden() ? barBelow->geometry().top() - kOverlayGap
                                                       : viewport->height() - kOverlayMargin;
  const int y = std::max(kOverlayMargin, (kOverlayMargin + bottom - size.height()) / 2);
  return QRect(QPoint(kOverlayMargin, y), size);
}

// Where a panel width wide may go beside the rail: inside the viewport's margins and
// above any bottom bar it would otherwise cover.
QRect railPanelArea(const QWidget* viewport,
                    const QRect& rail,
                    int width,
                    const QWidget* barAbove,
                    const std::vector<const QWidget*>& barsBelow) {
  const int left = rail.right() + 1 + kRailPanelGap;
  const QRect column(left, 0, width, viewport->height());
  const int top = barAbove && !barAbove->isHidden() && barAbove->geometry().intersects(column)
                      ? barAbove->geometry().bottom() + 1 + kOverlayGap
                      : kOverlayMargin;
  int bottom = viewport->height() - kOverlayMargin;
  for (const QWidget* bar : barsBelow) {
    if (bar && !bar->isHidden() && bar->geometry().intersects(column)) {
      bottom = std::min(bottom, bar->geometry().top() - kOverlayGap);
    }
  }
  return {left, top, width, std::max(1, bottom - top)};
}

// Top-aligned with the rail, shortened and lifted to stay inside area.
QRect railPanelGeometry(const QRect& area, const QRect& rail, const QSize& size) {
  const int height = std::min(size.height(), area.height());
  const int y =
      std::clamp(rail.top(), area.top(), std::max(area.top(), area.top() + area.height() - height));
  return {area.left(), y, size.width(), height};
}

// "Name (shortcut)", the tooltip of a rail tool that applies.
QString railToolTip(const QAction* action) {
  const QKeySequence key = action->shortcut();
  return key.isEmpty() ? action->text()
                       : QStringLiteral("%1 (%2)").arg(action->text(),
                                                       key.toString(QKeySequence::NativeText));
}

// A viewport of the view, in the view's logical pixels.
QRect viewportRect(const QWidget* view, const double viewport[4]) {
  const int left = static_cast<int>(std::lround(viewport[0] * view->width()));
  const int top = static_cast<int>(std::lround((1.0 - viewport[3]) * view->height()));
  const int right = static_cast<int>(std::lround(viewport[2] * view->width()));
  const int bottom = static_cast<int>(std::lround((1.0 - viewport[1]) * view->height()));
  return {left, top, right - left, bottom - top};
}

// A tile's legend in its bottom-right corner, lifted above its pane's pager where that
// would cover it. A whole pane large enough takes the full card; any other tile the form
// its size calls for.
QRect legendGeometry(const QRect& tile, ColorBarWidget* legend, bool whole, const QRect& pager) {
  const bool full = whole && legendFormFor(tile.size()) == LegendForm::Full;
  const int margin = full ? kOverlayMargin : kFacetLegendMargin;
  QSize size;
  if (full) {
    legend->setForm(LegendForm::Full);
    size = legend->sizeHint();
    size.setWidth(std::min(size.width(), std::max(1, tile.width() - 2 * margin)));
  } else {
    size = legend->fitPanel(tile.size(), margin);
  }
  const int x = tile.right() + 1 - margin - size.width();
  int bottom = tile.bottom() + 1 - margin;
  if (pager.isValid() && pager.intersects(QRect(x, tile.top(), size.width(), tile.height()))) {
    bottom = std::min(bottom, pager.top() - kOverlayGap);
  }
  size.setHeight(std::min(
      size.height(), std::max(legend->minimumSizeHint().height(), bottom - tile.top() - margin)));
  return {x, bottom - size.height(), size.width(), size.height()};
}

MenuItem actionItem(QAction* action, const QString& group = {}) {
  SearchItem row;
  row.text = action->text();
  row.shortcut = action->shortcut().toString(QKeySequence::NativeText);
  row.current = action->isChecked();
  row.group = group;
  row.icon = action->icon();
  row.enabled = action->isEnabled();
  if (!row.enabled)
    row.toolTip = action->toolTip();
  return {row, [action]() { action->trigger(); }};
}

QString scalarTitle(const ScalarField& field) {
  QString title = overlay::fromView(field.name);
  if (field.association == FieldAssociation::Cell) {
    title += QStringLiteral(" (cells)");
  }
  return title;
}

// The surface preview shows brush size. The cursor only distinguishes it from the camera.
QCursor makeBrushCursor() {
  constexpr int kSize = 20;
  QPixmap pix(kSize, kSize);
  pix.fill(Qt::transparent);
  QPainter painter(&pix);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(QColor(20, 20, 20, 200), 2.0));
  painter.drawEllipse(2, 2, kSize - 4, kSize - 4);
  painter.setPen(QPen(QColor(255, 255, 255, 220), 1.0));
  painter.drawEllipse(2, 2, kSize - 4, kSize - 4);
  return QCursor(pix, kSize / 2, kSize / 2);
}

// Legend rows for a categorical field: its labels in their order with the LUT's colors,
// then NaN if present (see categoryValue).
std::vector<LegendEntry> categoricalEntries(vtkLookupTable* lut, const ScalarAnalysis& analysis) {
  std::vector<LegendEntry> entries;
  if (!lut) {
    return entries;
  }
  entries.reserve(analysis.labels.size() + (analysis.hasNaN() ? 1 : 0));
  for (const Label& label : analysis.labels) {
    const vtkIdType row = lut->GetAnnotatedValueIndex(label.value);
    if (row < 0 || row >= lut->GetNumberOfTableValues()) {
      return entries;
    }
    double rgba[4];
    lut->GetTableValue(row, rgba);
    entries.push_back({QString::fromStdString(analysis.displayValue(label.value)),
                       overlay::toQColor({rgba[0], rgba[1], rgba[2]}),
                       QString::fromStdString(label.name),
                       analysis.usage.count(label.value) > 0});
    if (label.name.empty()) {
      const auto& annotation = lut->GetAnnotation(row);
      if (!annotation.empty() && annotation.front() == '#')
        entries.back().alias = QString::fromStdString(annotation);
    }
  }
  if (analysis.hasNaN()) {
    const double* rgba = lut->GetNanColor();
    entries.push_back({QString(),
                       overlay::toQColor({rgba[0], rgba[1], rgba[2]}),
                       QStringLiteral("NaN / No value")});
  }
  return entries;
}

// Digits select their own values even after reordering. Give spare keys to other
// labels in legend order, leaving 0 and the NaN row out of the shortcuts.
void assignShortcuts(std::vector<LegendEntry>& entries, const std::vector<Label>& labels) {
  std::array<bool, 10> used{};
  const auto count = std::min(entries.size(), labels.size());
  for (size_t i = 0; i < count; ++i) {
    const double value = labels[i].value;
    if (value >= 1 && value <= 9 && value == std::trunc(value)) {
      entries[i].shortcut = static_cast<int>(value);
      used[static_cast<size_t>(value)] = true;
    }
  }
  size_t digit = 1;
  for (size_t i = 0; i < count; ++i) {
    if (entries[i].shortcut || labels[i].value == 0)
      continue;
    while (digit < used.size() && used[digit])
      ++digit;
    if (digit == used.size())
      break;
    entries[i].shortcut = static_cast<int>(digit++);
  }
}

// The palettes a categorical field can take, each with the colors of the field's first
// categories under it; Custom only while the field has colors of its own.
std::vector<PaletteOption> paletteOptions(const ScalarAnalysis& analysis) {
  constexpr size_t kStrip = 8;
  const auto strip = [&analysis](const CategoryColoring& coloring) {
    std::vector<QColor> colors;
    size_t rank = 0;
    for (auto value = analysis.usage.begin(); value != analysis.usage.end() && rank < kStrip;
         ++value, ++rank) {
      colors.push_back(
          overlay::toQColor(categoryColor(coloring, analysis.fileColors, value->first, rank)));
    }
    return colors;
  };
  std::vector<PaletteOption> options;
  for (const CategoryPalette& palette : categoryPalettes()) {
    CategoryColoring coloring;
    coloring.commonValues = analysis.coloring.commonValues;
    coloring.palette = &palette;
    const bool fromFile = &palette == &categoryPalettes().front() && !analysis.fileColors.empty();
    options.push_back(
        {overlay::fromView(palette.id),
         overlay::fromView(palette.label),
         fromFile ? QStringLiteral("The file's colors") : overlay::fromView(palette.detail),
         strip(coloring)});
  }
  if (!analysis.coloring.customColors.empty()) {
    CategoryColoring custom = analysis.coloring;
    custom.custom = true;
    options.push_back(
        {overlay::fromView(kCustomPaletteId),
         QStringLiteral("Custom"),
         QStringLiteral("Your colors over %1").arg(overlay::fromView(custom.customBase->label)),
         strip(custom)});
  }
  return options;
}

// The PaletteOption id of how a field is colored now.
QString paletteId(const CategoryColoring& coloring) {
  return overlay::fromView(coloring.custom ? kCustomPaletteId : coloring.palette->id);
}

// The category value shown at categoricalEntries()[entry].
std::optional<double> categoryValue(const ScalarAnalysis& analysis, int entry) {
  if (analysis.hasNaN() && entry >= 0 && static_cast<size_t>(entry) == analysis.labels.size()) {
    return std::numeric_limits<double>::quiet_NaN();
  }
  if (entry < 0 || static_cast<size_t>(entry) >= analysis.labels.size()) {
    return std::nullopt;
  }
  return analysis.labels[static_cast<size_t>(entry)].value;
}

// The entry of categoricalEntries that shows value; -1 for none.
int labelEntry(const ScalarAnalysis& analysis, double value) {
  const auto found = std::find_if(analysis.labels.begin(),
                                  analysis.labels.end(),
                                  [value](const Label& label) { return label.value == value; });
  return found == analysis.labels.end()
             ? -1
             : static_cast<int>(std::distance(analysis.labels.begin(), found));
}

// What the legend's rows or bar cannot show, e.g. "Cells · 3 categories".
QString legendSubtitle(std::optional<FieldAssociation> association,
                       const ScalarAnalysis& analysis) {
  QStringList parts;
  if (association) {
    parts << (*association == FieldAssociation::Cell ? QStringLiteral("Cells")
                                                     : QStringLiteral("Points"));
  }
  if (analysis.categorical) {
    parts << QStringLiteral("%1 categories").arg(analysis.labels.size());
  } else {
    parts << (analysis.colormap.map->group == ColormapGroup::Cyclic ? QStringLiteral("cyclic")
                                                                    : QStringLiteral("continuous"));
  }
  return parts.join(QStringLiteral(" · "));
}

// VTK display coordinates of a point in widget: device pixels from the bottom-left.
std::array<double, 2> displayPoint(const QWidget* widget, const QPointF& pos) {
  const double ratio = widget->devicePixelRatioF();
  return {pos.x() * ratio, (widget->height() - pos.y()) * ratio};
}

// The point of widget at VTK display coordinates, the inverse of displayPoint.
QPointF widgetPoint(const QWidget* widget, const std::array<double, 2>& display) {
  const double ratio = widget->devicePixelRatioF();
  return {display[0] / ratio, widget->height() - display[1] / ratio};
}

bool insideScrollArea(QWidget* widget, const QWidget* stop) {
  for (; widget && widget != stop; widget = widget->parentWidget()) {
    if (qobject_cast<QAbstractScrollArea*>(widget)) {
      return true;
    }
  }
  return false;
}

std::optional<std::array<double, 3>> lutRgb(const std::optional<QColor>& color) {
  if (!color) {
    return std::nullopt;
  }
  return std::array<double, 3>{static_cast<double>(color->redF()),
                               static_cast<double>(color->greenF()),
                               static_cast<double>(color->blueF())};
}

class MeshViewport : public QVTKOpenGLNativeWidget {
public:
  MeshViewport(QWidget* parent, std::function<void()> onResize)
      : QVTKOpenGLNativeWidget(parent), onResize_(std::move(onResize)) {}

protected:
  void resizeEvent(QResizeEvent* event) override {
    // VTK must receive the new pixel size before the grid and camera are fitted.
    QVTKOpenGLNativeWidget::resizeEvent(event);
    onResize_();
  }

private:
  std::function<void()> onResize_;
};

// Event filter that keeps VTK interactions predictable:
// - swallow hover-only motion to avoid implicit rotate state,
// - route wheel zoom through a single camera-dolly path,
// - handle the Space (play or cycle fields) and quit hotkeys.
class VtkMouseFilter : public QObject {
public:
  // onPointerEvent gets first refusal on presses, moves (hover included) and releases
  // over the view; true consumes the event. onHover gets where the pointer hovers the
  // view with no button held, also after a release or zoom changed what lies
  // under it, and std::nullopt once it stops: a press or drag, leaving the view,
  // moving onto an overlay, or onPointerEvent consuming the event. onClick gets where a
  // left or right press was released without dragging, before the release's onHover.
  // onZoom gets the factor a wheel turn or pinch moves the camera by.
  explicit VtkMouseFilter(QWidget* vtkRoot,
                          std::function<void(Qt::KeyboardModifiers)> onSpace,
                          std::function<bool(QMouseEvent*)> onPointerEvent,
                          std::function<void(const std::optional<QPointF>&)> onHover,
                          std::function<void(const QPointF&, Qt::MouseButton)> onClick,
                          std::function<void(double factor)> onZoom,
                          QObject* parent = nullptr)
      : QObject(parent), vtkRoot_(vtkRoot), onSpace_(std::move(onSpace)),
        onPointerEvent_(std::move(onPointerEvent)), onHover_(std::move(onHover)),
        onClick_(std::move(onClick)), onZoom_(std::move(onZoom)) {
    if (vtkRoot_) {
      connect(vtkRoot_, &QObject::destroyed, this, [this] { vtkRoot_ = nullptr; });
    }
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    auto* widget = qobject_cast<QWidget*>(watched);
    QWidget* vtkRoot = vtkRoot_;
    if (!widget || !vtkRoot) {
      return QObject::eventFilter(watched, event);
    }

    const bool insideVtkWidget = (widget == vtkRoot || vtkRoot->isAncestorOf(widget));
    if (!insideVtkWidget) {
      // A focused slice view keeps the viewer's keys.
      return (qobject_cast<SliceView*>(widget) && handleKey(event)) ||
             QObject::eventFilter(watched, event);
    }

    // Overlays (rail, panels, legends, bars) handle their own events. A wheel turn
    // over one scrolls a list or does nothing; it never zooms the view behind.
    if (widget != vtkRoot) {
      if (event->type() == QEvent::Enter) {
        hover(std::nullopt);
      }
      if (event->type() == QEvent::Wheel && !insideScrollArea(widget, vtkRoot)) {
        return true;
      }
      return QObject::eventFilter(watched, event);
    }

    // The brush gets first dibs on pointer events so a paint stroke is not also
    // interpreted as a camera rotate/dolly by VTK.
    if (onPointerEvent_ &&
        (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseMove ||
         event->type() == QEvent::MouseButtonRelease)) {
      if (onPointerEvent_(static_cast<QMouseEvent*>(event))) {
        pressedAt_.reset();
        hover(std::nullopt);
        return true;
      }
    }

    switch (event->type()) {
    case QEvent::MouseMove: {
      auto* me = static_cast<QMouseEvent*>(event);
      if (me->buttons() == Qt::NoButton) {
        hover(mouseLocalPos(me));
        return true; // swallow hover‐only moves
      }
      if (pressedAt_ && (mouseLocalPos(me) - *pressedAt_).manhattanLength() >=
                            QApplication::startDragDistance()) {
        pressedAt_.reset(); // a drag, which turns the camera
      }
      hover(std::nullopt);
      break;
    }
    case QEvent::MouseButtonPress: {
      auto* me = static_cast<QMouseEvent*>(event);
      const bool clickable = me->button() == Qt::LeftButton || me->button() == Qt::RightButton;
      if (clickable && me->buttons() == me->button()) {
        pressedAt_ = mouseLocalPos(me);
        pressedButton_ = me->button();
      } else {
        pressedAt_.reset();
      }
      hover(std::nullopt);
      break;
    }
    case QEvent::Leave:
      hover(std::nullopt);
      break;
    case QEvent::MouseButtonRelease: {
      auto* me = static_cast<QMouseEvent*>(event);
      if (me->button() == pressedButton_ && pressedAt_ && onClick_) {
        onClick_(mouseLocalPos(me), pressedButton_);
      }
      pressedAt_.reset();
      if (me->buttons() == Qt::NoButton) {
        hover(mouseLocalPos(me));
      }
      break;
    }
    case QEvent::Wheel: {
      auto* we = static_cast<QWheelEvent*>(event);
      const int delta = we->pixelDelta().isNull() ? we->angleDelta().y() : we->pixelDelta().y();
      if (delta != 0 && onZoom_) {
        onZoom_(std::pow(1.20, delta / 120.0));
        hover(we->position());
      }
      return true;
    }
    case QEvent::NativeGesture: {
      const auto* gesture = static_cast<QNativeGestureEvent*>(event);
      if (gesture->gestureType() == Qt::ZoomNativeGesture && onZoom_) {
        onZoom_(1.0 + gesture->value());
        hover(gesturePos(widget, gesture));
      }
      return true;
    }
    case QEvent::HoverMove:
    case QEvent::Gesture:
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
      return true; // VTK would turn the camera with these
    default:
      if (handleKey(event)) {
        return true;
      }
      break;
    }
    return QObject::eventFilter(watched, event);
  }

private:
  // Space and Q, which no QAction carries; true when consumed.
  bool handleKey(QEvent* event) {
    if (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease &&
        event->type() != QEvent::ShortcutOverride) {
      return false;
    }
    auto* ke = static_cast<QKeyEvent*>(event);
    if (event->type() == QEvent::ShortcutOverride) {
      if (ke->key() == Qt::Key_Space || ke->key() == Qt::Key_Q) {
        ke->accept();
        return true;
      }
      return false;
    }
    const bool pressed = event->type() == QEvent::KeyPress;
    if (pressed && ke->key() == Qt::Key_Space && onSpace_) {
      onSpace_(ke->modifiers());
      return true;
    }
    // Closing rather than quitting lets the window ask about unsaved labels.
    if (pressed && ke->key() == Qt::Key_Q) {
      vtkRoot_->window()->close();
      return true;
    }
    return false;
  }

  void hover(const std::optional<QPointF>& pos) const {
    if (onHover_) {
      onHover_(pos);
    }
  }

  // Not a QPointer: clang-analyzer 18 reports a false use-after-free in
  // ~QWeakPointer when it analyzes this class's implicit destructor.
  QWidget* vtkRoot_;
  std::function<void(Qt::KeyboardModifiers)> onSpace_;
  std::function<bool(QMouseEvent*)> onPointerEvent_;
  std::function<void(const std::optional<QPointF>&)> onHover_;
  std::function<void(const QPointF&, Qt::MouseButton)> onClick_;
  std::function<void(double factor)> onZoom_;
  std::optional<QPointF> pressedAt_; // where a press that may become a click began
  Qt::MouseButton pressedButton_ = Qt::NoButton;
};

constexpr size_t kMaxUndo = 50;

// The bytes of mesh in the format suffix names: legacy vtk, vtp or vtu. std::nullopt
// when the writer reports an error, which it can do while Write() returns 1.
std::optional<std::string> serializeMesh(vtkDataSet* shown, const QString& suffix) {
  // Text arrays show as numbers; a file gets them back as text.
  const vtkSmartPointer<vtkDataSet> file = withTextArrays(shown);
  vtkDataSet* mesh = file;
  const auto written = [](vtkAlgorithm* writer, int status) {
    return status != 0 && writer->GetErrorCode() == vtkErrorCode::NoError;
  };
  if (suffix == QStringLiteral("vtk")) {
    // Rendering moves the tables a file attached off their arrays (see
    // fileLookupTable); a legacy file keeps them only when they are back on.
    std::vector<vtkDataArray*> restored;
    for (vtkDataSetAttributes* data : {static_cast<vtkDataSetAttributes*>(mesh->GetPointData()),
                                       static_cast<vtkDataSetAttributes*>(mesh->GetCellData())}) {
      for (int i = 0; i < data->GetNumberOfArrays(); ++i) {
        vtkDataArray* array = data->GetArray(i);
        if (array && !array->GetLookupTable()) {
          if (vtkLookupTable* table = fileLookupTable(array)) {
            array->SetLookupTable(table);
            restored.push_back(array);
          }
        }
      }
    }
    auto w = vtkSmartPointer<vtkDataSetWriter>::New();
    w->WriteToOutputStringOn();
    w->SetInputData(mesh);
    w->SetFileTypeToBinary();
    const bool ok = written(w, w->Write());
    for (vtkDataArray* array : restored) {
      array->SetLookupTable(nullptr);
    }
    return ok ? std::optional<std::string>(w->GetOutputStdString()) : std::nullopt;
  }
  if (auto* pd = vtkPolyData::SafeDownCast(mesh); pd && suffix == QStringLiteral("vtp")) {
    auto w = vtkSmartPointer<vtkXMLPolyDataWriter>::New();
    w->WriteToOutputStringOn();
    w->SetInputData(pd);
    w->SetDataModeToBinary(); // VTK 9.1's reader can't read its own appended-mode output
    return written(w, w->Write()) ? std::optional<std::string>(w->GetOutputString()) : std::nullopt;
  }
  if (auto* ug = vtkUnstructuredGrid::SafeDownCast(mesh); ug && suffix == QStringLiteral("vtu")) {
    auto w = vtkSmartPointer<vtkXMLUnstructuredGridWriter>::New();
    w->WriteToOutputStringOn();
    w->SetInputData(ug);
    w->SetDataModeToBinary();
    return written(w, w->Write()) ? std::optional<std::string>(w->GetOutputString()) : std::nullopt;
  }
  return std::nullopt;
}

} // namespace

bool writeMesh(vtkDataSet* mesh, const QString& format, const QString& path) {
  const auto bytes = serializeMesh(mesh, format);
  QSaveFile file(path);
  return bytes && file.open(QIODevice::WriteOnly) &&
         file.write(bytes->data(), static_cast<qint64>(bytes->size())) ==
             static_cast<qint64>(bytes->size()) &&
         file.commit();
}

ViewerWindow::ViewerWindow(MeshLoadResult loadResult, const ViewerOptions& options, QWidget* parent)
    : ViewerWindow(std::move(loadResult),
                   options,
                   vtkSmartPointer<vtkGenericOpenGLRenderWindow>::New(),
                   parent) {}

ViewerWindow::ViewerWindow(MeshLoadResult loadResult,
                           const ViewerOptions& options,
                           const vtkSmartPointer<vtkGenericOpenGLRenderWindow>& renderWindow,
                           QWidget* parent)
    : QMainWindow(parent), load_(std::move(loadResult)), options_(options),
      temporal_(load_.temporal) {
  setupWindowTitle();
  resize(1300, 980);
  codeTextArrays(rawMeshPointers(load_.meshes.meshes));

  colorParts();
  buildViewport(renderWindow);

  qApp->installEventFilter(new VtkMouseFilter(
      vtkWidget_,
      [this](Qt::KeyboardModifiers modifiers) {
        switch (spaceAction(modifiers, playbackBar_ != nullptr)) {
        case SpaceAction::PlayPause:
          if (playbackBar_) {
            playOrPause(!playbackBar_->isPlaying());
          }
          break;
        case SpaceAction::NextField:
          stepPane(activePane_, 1);
          break;
        case SpaceAction::PreviousField:
          stepPane(activePane_, -1);
          break;
        }
      },
      [this](QMouseEvent* e) {
        if (e->type() == QEvent::MouseButtonPress) {
          if (const auto pane = paneAt(mouseLocalPos(e))) {
            setActivePane(*pane);
          }
        }
        return handleBrushPointer(e);
      },
      // While painting, the hover belongs to the brush preview. A pinned card
      // stays at its pin, which a turn or zoom of the camera may have moved.
      [this](const std::optional<QPointF>& pos) {
        if (painting() && pos)
          updateBrushPreview(*pos);
        else
          clearBrushPreview();
        if (pin_) {
          refreshProbe();
        } else if (pos && probeAction_ && probeAction_->isChecked() && !painting()) {
          requestProbe(*pos);
        } else {
          hideProbe();
        }
      },
      [this](const QPointF& pos, Qt::MouseButton button) {
        if (button == Qt::RightButton) {
          if (const auto pane = paneAt(pos)) {
            showPaneMenu(*pane, vtkWidget_->mapToGlobal(pos.toPoint()));
          }
        } else if (probeAction_ && probeAction_->isChecked() && !painting()) {
          pinProbe(pos);
        }
      },
      [this](double factor) { renderer_.dolly(factor); },
      this));

  setupPanes();
  buildRail();
  syncLayoutMetrics();
  panesChanged();
  // Linked files follow the first, and a second turn would take them back to one field.
  for (size_t pane = 0; options_.explode && pane < renderer_.panes().size(); ++pane) {
    if (!exploded(pane)) {
      explode(pane);
    }
  }
  if (options_.annotate && brushAction_->isEnabled())
    toggleBrush();
  if (playbackBar_) {
    restartTrace(); // its label, until a pin gives it a trace
  }
  // A press anywhere else in the view closes the open panel and still does its own job, so
  // a drag on the view still rotates. The rail's buttons toggle and switch panels; the
  // field list and the palette sit above the panel and close on a press of their own.
  // Installed after VtkMouseFilter, so it sees the presses a stroke takes.
  qApp->installEventFilter(new OutsidePress(
      vtkWidget_,
      {rail_, layersPanel_, colorPanel_, stylePanel_, menu_, palette_},
      [this]() {
        if (QAction* open = panels_->checkedAction()) {
          open->setChecked(false);
        }
      },
      this));
  vtkWidget_->setFocus();
}

ViewerWindow::~ViewerWindow() = default;

void ViewerWindow::colorParts() {
  const auto& meshes = load_.meshes;
  for (size_t i = partColors_.size(); i < meshes.meshes.size(); ++i) {
    if (i < meshes.partHasColors.size() && meshes.partHasColors[i] &&
        i < meshes.partColors.size()) {
      partColors_.push_back(meshes.partColors[i]);
    } else {
      // The first color is gray, which would hide a label's outline on a gray volume.
      partColors_.push_back(
          generateDistinctColor(static_cast<int>(i + (load_.volumes.empty() ? 0 : 1))));
    }
  }
}

void ViewerWindow::buildSliceViews() {
  volumeScene_ = std::make_unique<VolumeScene>(load_.volumes, partColors_);
  // The gaps between the views show the window behind them.
  QWidget* central = vtkWidget_->parentWidget();
  QPalette frame = central->palette();
  frame.setColor(QPalette::Window, overlay::kPopupSurface);
  central->setPalette(frame);
  central->setAutoFillBackground(true);
  auto* column = new QWidget(central);
  auto* beside = static_cast<QHBoxLayout*>(central->layout());
  beside->setSpacing(kSliceViewGap);
  beside->addWidget(column, 2);
  auto* layout = new QVBoxLayout(column);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(kSliceViewGap);
  for (const SliceOrientation orientation :
       {SliceOrientation::Axial, SliceOrientation::Coronal, SliceOrientation::Sagittal}) {
    auto* view = new SliceView(*volumeScene_, orientation, column);
    connect(view, &SliceView::sceneChanged, this, &ViewerWindow::refreshSliceViews);
    connect(view, &SliceView::enlargeToggled, this, [this, view]() {
      enlargeSliceView(enlarged_ ? nullptr : view);
    });
    layout->addWidget(view, 1);
    sliceViews_.push_back(view);
  }
  fillAction_ =
      new QAction(lucideIcon(Lucide::Brush, kRailIconSize), QStringLiteral("Fill labels"), this);
  fillAction_->setCheckable(true);
  fillAction_->setShortcut(QKeySequence(Qt::Key_M));
  fillAction_->setEnabled(volumeScene_->hasLabels());
  addAction(fillAction_);
  connect(fillAction_, &QAction::toggled, this, [this](bool filled) {
    volumeScene_->setOutline(!filled);
    refreshSliceViews();
  });
}

void ViewerWindow::enlargeSliceView(SliceView* view) {
  enlarged_ = view;
  for (SliceView* each : sliceViews_) {
    each->setVisible(!view || each == view);
    each->setEnlarged(view != nullptr);
  }
  auto* beside = static_cast<QHBoxLayout*>(vtkWidget_->parentWidget()->layout());
  beside->setStretch(0, view ? 1 : 3);
  beside->setStretch(1, view ? 3 : 2);
  layoutOverlays();
}

void ViewerWindow::refreshSliceViews() {
  for (SliceView* view : sliceViews_) {
    view->refresh();
  }
  vtkWidget_->renderWindow()->Render();
}

void ViewerWindow::setupWindowTitle() {
  if (load_.meshes.names.empty() && !load_.volumes.empty()) {
    setWindowTitle(QFileInfo(overlay::fromView(load_.volumes.front().path)).fileName() +
                   QStringLiteral("[*] - vv"));
    return;
  }
  if (load_.meshes.names.empty() || load_.meshes.names.front().empty()) {
    setWindowTitle(QStringLiteral("vv[*]"));
    return;
  }

  const QString source = overlay::fromView(load_.meshes.names.front());
  const bool stdinSource = source == QStringLiteral("-");
  const QFileInfo file(source);
  QString title = stdinSource ? QStringLiteral("Standard input") : file.fileName();
  if (load_.meshes.groups.size() > 1) {
    title += QStringLiteral(" + %1 more").arg(load_.meshes.groups.size() - 1);
  } else if (!stdinSource && !resultMesh_) {
    setWindowFilePath(file.absoluteFilePath());
  }
  setWindowTitle(title + QStringLiteral("[*] - vv"));
}

void ViewerWindow::buildViewport(vtkGenericOpenGLRenderWindow* renderWindow) {
  auto* central = new QWidget(this);
  auto* layout = new QHBoxLayout(central);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  // The VTK 3‑D view
  vtkWidget_ = new MeshViewport(central, [this]() { onViewportResize(); });
  vtkWidget_->setFocusPolicy(Qt::StrongFocus);
  vtkWidget_->setAttribute(Qt::WA_AcceptTouchEvents, false);
  vtkWidget_->ungrabGesture(Qt::PinchGesture); // VTK's grab keeps the native gestures from us
  layout->addWidget(vtkWidget_, 3);
  if (!load_.volumes.empty()) {
    buildSliceViews();
  }
  setCentralWidget(central);

  renderWindow->SetMultiSamples(0);
  renderWindow->SetDesiredUpdateRate(120.0);
  vtkWidget_->setRenderWindow(renderWindow);

  renderer_.setRenderContext(renderWindow, vtkWidget_->interactor());

  // Opened from the rail's Layers button.
  layersPanel_ = new LayersPanel(vtkWidget_);
  layersPanel_->setVisible(false);
  connect(
      layersPanel_, &LayersPanel::visibilityBatchChanged, this, &ViewerWindow::changeVisibility);
  QObject::connect(
      layersPanel_, &LayersPanel::expansionChanged, this, [this]() { layoutOverlays(); });
  connect(layersPanel_, &LayersPanel::addRequested, this, &ViewerWindow::chooseSegmentation);

  // Opened from the rail's Color button; it edits colorField().
  colorPanel_ = new ColorPanel(vtkWidget_);
  colorPanel_->setVisible(false);
  connectColors(colorPanel_, std::nullopt);
  QObject::connect(colorPanel_, &ColorPanel::outOfRangeChosen, this, [this](OutOfRange outside) {
    const auto field = colorField();
    if (field && renderer_.setOutOfRange(*field, outside)) {
      fieldChanged(*field);
    }
  });

  // Zero-delay single shot: one pick per event-loop turn, at the latest position.
  probeTimer_ = new QTimer(this);
  probeTimer_->setSingleShot(true);
  probeTimer_->setInterval(0);
  QObject::connect(probeTimer_, &QTimer::timeout, this, [this]() { showProbe(); });

  // What an action did, briefly, at the top of the view.
  notice_ = new Notice(vtkWidget_);

  // Opened from a pane's pager. A Single pane lists plain geometry before its fields.
  menu_ = new Menu(vtkWidget_);
  // Back to the view, so Space cycles again.
  QObject::connect(menu_, &Menu::closed, this, [this]() {
    vtkWidget_->setFocus();
    refreshProbe();
  });

  // Opened with Ctrl+K (Cmd+K on macOS).
  palette_ = new CommandPalette(vtkWidget_);
  palette_->setVisible(false);
  // Back to the view, so Space cycles again.
  QObject::connect(palette_, &CommandPalette::closed, this, [this]() {
    vtkWidget_->setFocus();
    refreshProbe();
  });

  // Opened from the rail's Style button.
  stylePanel_ = new StylePanel(vtkWidget_);
  stylePanel_->setVisible(false);
  QObject::connect(stylePanel_, &StylePanel::styleChosen, this, [this](SurfaceStyle style) {
    SurfaceLook look = renderer_.getSurfaceLook();
    look.style = style;
    setSurfaceLook(look);
  });
  QObject::connect(stylePanel_, &StylePanel::xrayOpacityChosen, this, [this](double opacity) {
    SurfaceLook look = renderer_.getSurfaceLook();
    look.xrayOpacity = opacity;
    setSurfaceLook(look);
  });
  QObject::connect(stylePanel_, &StylePanel::glassDensityChosen, this, [this](double density) {
    SurfaceLook look = renderer_.getSurfaceLook();
    look.glassDensity = density;
    setSurfaceLook(look);
  });
}

void ViewerWindow::setupPanes(const ScalarField& initial) {
  renderer_.setup(
      load_.meshes.meshes, load_.meshes.groups, partColors_, initial, options_.commonCatLut);
  if (volumeScene_)
    renderer_.addImagePlanes(volumeScene_->planes(), volumeScene_->worldBounds());
  fillLayersPanel();
  vectorFields_ = collectFields(rawMeshPointers(load_.meshes.meshes), 3);

  const std::vector<SceneField>& fields = renderer_.fields();
  for (size_t field = 0; options_.fixedRange && field < fields.size(); ++field) {
    if (!fields[field].analysis.categorical) {
      renderer_.setFieldRange(field, (*options_.fixedRange)[0], (*options_.fixedRange)[1]);
    }
  }
  if (temporal_ && temporal_->playable()) {
    setupPlayback();
  }

  const std::vector<Pane>& panes = renderer_.panes();
  // A lone time series switches fields from its playback bar.
  const bool barPager = playbackBar_ && panes.size() == 1 && !panes.front().fields.empty();
  if (playbackBar_ && !barPager) {
    playbackBar_->hidePager();
  }
  for (size_t pane = 0; pane < panes.size(); ++pane) {
    PaneUi ui;
    if (panes.size() > 1) {
      ui.label =
          new PanelLabel(pane, overlay::fromView(load_.meshes.groups[pane].name), vtkWidget_);
    }
    if (!panes[pane].fields.empty()) {
      ui.pager = makePager(barPager ? std::optional<size_t>() : std::optional<size_t>(pane));
    }
    paneUi_.push_back(ui);
  }
  for (size_t tile = 0; tile < renderer_.tiles().size(); ++tile) {
    legends_.push_back(makeLegend(tile));
  }
  // Files with the same fields page through them together until told otherwise.
  renderer_.setFieldsLinked(panes.size() > 1 &&
                            std::all_of(panes.begin(), panes.end(), [&panes](const Pane& pane) {
                              return !pane.fields.empty() && pane.fields == panes.front().fields;
                            }));
}

// The legend follows whichever field its tile shows when the user acts on it.
// A capsule for the pane, or without one the playback bar's pager for the only pane.
ScalarPager* ViewerWindow::makePager(std::optional<size_t> capsule) {
  const size_t pane = capsule.value_or(0);
  ScalarPager* pager = capsule
                           ? new ScalarPager(PagerPlacement::Capsule,
                                             spaceAction(Qt::NoModifier, playbackBar_ != nullptr),
                                             vtkWidget_)
                           : playbackBar_->pager();
  connect(
      pager, &ScalarPager::stepRequested, this, [this, pane](int step) { stepPane(pane, step); });
  connect(pager, &ScalarPager::listRequested, this, [this, pane]() { openFieldList(pane); });
  connect(pager, &ScalarPager::explodeRequested, this, [this, pane]() { explode(pane); });
  return pager;
}

ColorBarWidget* ViewerWindow::makeLegend(size_t tile) {
  auto* legend = new ColorBarWidget(vtkWidget_);
  legend->setVisible(false);
  legend->setFocusPolicy(Qt::NoFocus);
  connect(legend, &ColorBarWidget::sizeHintChanged, this, &ViewerWindow::layoutPanes);
  connect(legend, &ColorBarWidget::removeRequested, this, [this, tile]() {
    const Tile& shown = renderer_.tiles()[tile];
    std::vector<size_t> fields = renderer_.panes()[shown.pane].shown;
    fields.erase(std::remove(fields.begin(), fields.end(), shown.field), fields.end());
    showFields(shown.pane, fields);
  });
  connect(legend, &ColorBarWidget::droppedAt, this, [this, tile](const QPoint& globalPos) {
    moveTile(tile, vtkWidget_->mapFromGlobal(globalPos));
  });
  // What the legend asks for its labels, of the field its tile shows then.
  const auto field = [this, tile]() { return renderer_.tiles()[tile].field; };
  connect(legend, &ColorBarWidget::labelChosen, this, [this, field](int entry) {
    if (const auto shown = field())
      selectLabel(*shown, entry);
  });
  connect(legend, &ColorBarWidget::labelTyped, this, [this, field](int entry, const QString& text) {
    if (const auto shown = field()) {
      typeLabel(*shown, entry, text);
    }
  });
  connect(legend, &ColorBarWidget::labelMoved, this, [this, field](int from, int to) {
    if (const auto shown = field()) {
      moveLabel(*shown, from, to);
    }
  });
  connect(legend,
          &ColorBarWidget::labelMenuRequested,
          this,
          [this, tile](int entry, const QRect& row) { showLabelMenu(tile, entry, row); });
  connect(legend, &ColorBarWidget::undoRequested, this, [this]() { undoLabels(); });
  connect(legend, &ColorBarWidget::saveRequested, this, [this]() { saveMesh(SaveMode::InPlace); });
  connectColors(legend, tile);
  return legend;
}

void ViewerWindow::connectColors(ColorControl* control, std::optional<size_t> tile) {
  const auto shown = [this, tile]() {
    return tile ? renderer_.tiles()[*tile].field : colorField();
  };
  connect(control,
          &ColorControl::colormapChosen,
          this,
          [this, shown](const QString& id, bool reversed) {
            if (const auto field = shown()) {
              chooseColormap(*field, id.toStdString(), reversed);
            }
          });
  connect(control, &ColorControl::clipRangeChanged, this, [this, shown](double lo, double hi) {
    if (const auto field = shown()) {
      clipField(*field, lo, hi);
    }
  });
  connect(control,
          &ColorControl::clipValueFormatChanged,
          this,
          [this, shown](ColorControl::Bound bound, ColorControl::ValueFormat format) {
            const auto field = shown();
            for (size_t other = 0; field && other < legends_.size(); ++other) {
              if (renderer_.tiles()[other].field == field) {
                legends_[other]->setClipValueFormat(bound, format);
              }
            }
          });
  connect(control,
          &ColorControl::categoryColorChanged,
          this,
          [this, shown](int entry, const std::optional<QColor>& color) {
            if (const auto field = shown()) {
              changeCategoryColor(*field, entry, color);
            }
          });
  connect(control, &ColorControl::paletteChosen, this, [this, shown](const QString& id) {
    if (const auto field = shown()) {
      chooseCategoryPalette(*field, id);
    }
  });
}

void ViewerWindow::changeVisibility(const std::vector<LayerVisibilityChange>& changes) {
  std::vector<PartVisibilityChange> parts;
  parts.reserve(changes.size());
  for (const auto& change : changes) {
    const auto& group = load_.meshes.groups[static_cast<size_t>(change.file)];
    parts.push_back({group.partIndices[static_cast<size_t>(change.part)], change.visible});
  }
  renderer_.setPartsVisible(parts);
  if (volumeScene_) {
    for (const PartVisibilityChange& part : parts) {
      volumeScene_->setPartVisible(part.part, part.visible);
    }
    for (SliceView* view : sliceViews_) {
      view->refresh();
    }
  }
  refreshProbe();
}

void ViewerWindow::fillLayersPanel() {
  std::vector<LayerFile> files;
  files.reserve(load_.meshes.groups.size());
  for (const MeshGroup& group : load_.meshes.groups) {
    LayerFile file;
    file.name = overlay::fromView(group.name);
    if (resultMesh_ && !group.partIndices.empty() && group.partIndices.front() == *resultMesh_ &&
        windowFilePath().isEmpty()) {
      file.path = QStringLiteral("Extension result");
    } else if (!group.partIndices.empty() &&
               group.partIndices.front() < load_.meshes.names.size()) {
      const QString path = overlay::fromView(load_.meshes.names[group.partIndices.front()]);
      file.path = path == QStringLiteral("-") ? QStringLiteral("Standard input")
                                              : QFileInfo(path).absoluteFilePath();
    }
    file.parts.reserve(group.partIndices.size());
    for (size_t partIndex : group.partIndices) {
      file.parts.push_back({overlay::fromView(load_.meshes.partNames[partIndex]),
                            overlay::toQColor(partColors_[partIndex])});
    }
    files.push_back(std::move(file));
  }
  layersPanel_->setFiles(files);
}

void ViewerWindow::setupPlayback() {
  vtkDataSet* mesh = load_.meshes.meshes[load_.temporalMesh];
  for (const ScalarField& field : collectFields({mesh}, 1)) {
    if (const auto index = renderer_.findField(field)) {
      temporalFields_.insert(*index);
    }
  }
  const int numSteps = temporal_->steps();
  std::vector<double> times;
  times.reserve(static_cast<size_t>(numSteps));
  for (int step = 0; step < numSteps; ++step) {
    times.push_back(temporal_->timeAt(step));
  }
  playbackBar_ = new PlaybackBar(std::move(times), vtkWidget_);
  playbackBar_->raise();
  playbackBar_->show();

  // HDF5 readers are not safe beside playback's reads on another thread, so the trace
  // reads a few frames per event-loop turn here, into a dataset of its own.
  traceFrame_ = vtkSmartPointer<vtkDataSet>::Take(mesh->NewInstance());
  traceTimer_ = new QTimer(playbackBar_);
  traceTimer_->setInterval(0);
  QObject::connect(traceTimer_, &QTimer::timeout, this, &ViewerWindow::readTrace);

  playTimer_ = new QTimer(playbackBar_);

  // Playback is clock-driven, not tick-driven: each timeout jumps to the frame the
  // elapsed time calls for. If decoding or rendering cannot keep up (high speeds,
  // heavy meshes) frames are dropped instead of queueing up, so the animation runs
  // at the requested rate rather than in slow motion.
  QObject::connect(playTimer_, &QTimer::timeout, this, [this, numSteps]() {
    const double elapsed = double(playClock_.elapsed()) / 1000.0;
    const int advance =
        static_cast<int>(elapsed * kPlaybackBaseFps * playbackBar_->speedMultiplier());
    int next = playAnchorStep_ + advance;
    if (next >= numSteps) {
      if (!playbackBar_->loopEnabled()) {
        playTimer_->stop();
        playbackBar_->setPlaying(false);
        showFrame(numSteps - 1);
        return;
      }
      next %= numSteps;
      playAnchorStep_ = next;
      playClock_.restart();
    }
    if (next != currentPlaybackStep_) {
      showFrame(next);
    }
  });

  QObject::connect(playbackBar_, &PlaybackBar::playToggled, this, [this](bool playing) {
    playOrPause(playing);
  });

  QObject::connect(playbackBar_, &PlaybackBar::stepRequested, this, [this](int step) {
    showFrame(step);
    restartPlayClock();
  });

  // The arrows step a frame like the bar's buttons; a text field with the focus keeps them.
  for (const auto key : {Qt::Key_Left, Qt::Key_Right}) {
    const int delta = key == Qt::Key_Left ? -1 : 1;
    auto* action = new QAction(playbackBar_);
    action->setShortcut(QKeySequence(key));
    addAction(action);
    QObject::connect(action, &QAction::triggered, this, [this, delta]() {
      const int step = std::clamp(currentPlaybackStep_ + delta, 0, temporal_->steps() - 1);
      if (step != currentPlaybackStep_) {
        showFrame(step);
        restartPlayClock();
      }
    });
  }

  QObject::connect(playbackBar_, &PlaybackBar::speedChanged, this, [this](double) {
    restartPlayClock();
    if (playTimer_->isActive()) {
      applyPlayTimerInterval();
    }
  });
}

void ViewerWindow::showFrame(int step) {
  if (!temporal_ || step < 0 || step >= temporal_->steps() || load_.meshes.meshes.empty()) {
    return;
  }
  temporal_->readStepInto(step, load_.meshes.meshes[load_.temporalMesh]);
  renderer_.refreshAfterDataChange(load_.temporalMesh);
  currentPlaybackStep_ = step;
  if (playbackBar_) {
    playbackBar_->setStep(step);
  }
  if (colorPanel_->isVisible()) {
    updateColorRange();
  }
  refreshProbe();
}

void ViewerWindow::playOrPause(bool playing) {
  playbackBar_->setPlaying(playing);
  if (!playing) {
    playTimer_->stop();
    return;
  }
  // Restart from the beginning if paused at the last frame.
  if (currentPlaybackStep_ >= temporal_->steps() - 1) {
    showFrame(0);
  }
  restartPlayClock();
  applyPlayTimerInterval();
  playTimer_->start();
}

void ViewerWindow::restartPlayClock() {
  playAnchorStep_ = currentPlaybackStep_;
  playClock_.restart();
}

void ViewerWindow::applyPlayTimerInterval() {
  const double fps = kPlaybackBaseFps * playbackBar_->speedMultiplier();
  playTimer_->setInterval(std::max(4, static_cast<int>(std::round(1000.0 / fps))));
}

bool ViewerWindow::paintable() const {
  const auto& files = load_.meshes;
  return !files.meshes.empty() && files.groups.size() == 1 &&
         std::adjacent_find(files.names.begin(), files.names.end(), std::not_equal_to<>()) ==
             files.names.end() &&
         !(temporal_ && temporal_->playable());
}

bool ViewerWindow::labelsEditable(size_t field) const {
  const auto& analysis = renderer_.fields()[field].analysis;
  if (!paintable() || !analysis.categorical)
    return false;
  auto* array = labelArray(field);
  if (!array)
    return false;
  // Undo must also be able to reconstruct the original integer IDs.
  const auto& values = analysis.usage;
  return values.empty() ||
         (storesValue(array, values.begin()->first) && storesValue(array, values.rbegin()->first));
}

vtkDataArray* ViewerWindow::labelArray(size_t field) const {
  const ScalarField& target = renderer_.fields()[field].field;
  auto* array = arrayForAssociation(renderer_.getPrimaryMesh(), target.name, target.association);
  return array && array->GetNumberOfComponents() == 1 ? array : nullptr;
}

LabelCheck
ViewerWindow::checkLabel(size_t field, int entry, const QString& text, Label* parsed) const {
  const SceneField& scene = renderer_.fields()[field];
  const std::vector<Label>& labels = scene.analysis.labels;
  const Label* own = entry >= 0 && static_cast<size_t>(entry) < labels.size()
                         ? &labels[static_cast<size_t>(entry)]
                         : nullptr;
  if (text.isEmpty()) {
    return {};
  }
  const std::optional<Label> typed = parseLabel(text, &scene.analysis);
  if (!typed) {
    return {LabelCheck::Invalid,
            own ? QStringLiteral("Start with the value, like %1.").arg(labelText(*own))
                : QStringLiteral("Start with a number, like 0 LA.")};
  }
  vtkDataArray* array = labelArray(field);
  const QString value = QString::fromStdString(categoryText(typed->value));
  if (!array || !storesValue(array, typed->value)) {
    return {LabelCheck::Invalid,
            QStringLiteral("%1 cannot store %2.").arg(overlay::fromView(scene.field.name), value)};
  }
  if (parsed)
    *parsed = *typed;
  const auto clash = std::find_if(labels.begin(), labels.end(), [&](const Label& label) {
    return label.value == typed->value && &label != own;
  });
  if (clash != labels.end() && !own) {
    return {LabelCheck::Invalid,
            clash->name.empty() ? QStringLiteral("%1 is already in the list.").arg(value)
                                : QStringLiteral("%1 is already in the list as %2.")
                                      .arg(value, QString::fromStdString(clash->name))};
  }
  if (clash != labels.end()) {
    return {LabelCheck::Merges,
            QStringLiteral("%1 is %2. ↵ merges %3 into it.")
                .arg(value,
                     clash->name.empty() ? QStringLiteral("in use")
                                         : QString::fromStdString(clash->name),
                     labelName(*own))};
  }
  const auto use = own && typed->value != own->value ? scene.analysis.usageOf(own->value)
                                                     : ScalarAnalysis::Usage{};
  if (isTextField(array)) {
    const auto name = labelName(*typed);
    // Renumbering the first part can leave the old label in use in another part.
    if (std::any_of(labels.begin(), labels.end(), [&](const Label& label) {
          return (&label != own || use.elsewhere) && labelName(label) == name;
        }))
      return {LabelCheck::Invalid, QStringLiteral("Another label already saves as this text.")};
  }
  const auto count = use.primary;
  if (count > 0) {
    const bool cells = scene.field.association == FieldAssociation::Cell;
    return {LabelCheck::Fine,
            QStringLiteral("%1 %2 %3 %4.")
                .arg(QLocale(QLocale::English).toString(static_cast<qlonglong>(count)),
                     count == 1 ? (cells ? QStringLiteral("cell") : QStringLiteral("point"))
                                : (cells ? QStringLiteral("cells") : QStringLiteral("points")),
                     count == 1 ? QStringLiteral("becomes") : QStringLiteral("become"),
                     value)};
  }
  return {};
}

void ViewerWindow::typeLabel(size_t field, int entry, const QString& text) {
  const auto& analysis = renderer_.fields()[field].analysis;
  if (strokeValue_ || text.isEmpty() || entry >= static_cast<int>(analysis.labels.size()))
    return;
  Label typed;
  const auto kind = checkLabel(field, entry, text, &typed).kind;
  if (kind == LabelCheck::Invalid)
    return;
  if (kind == LabelCheck::Merges) {
    mergeLabel(field, analysis.labels[static_cast<size_t>(entry)].value, typed.value);
    return;
  }

  std::vector<Label> labels = analysis.labels;
  TupleChanges changes;
  if (entry < 0) {
    labels.push_back(typed);
    if (!annotating() || selection_->field == field) {
      selection_ = LabelSelection{field, typed.value};
      brushBar_->setTool(AnnotationTool::Rotate);
    }
  } else {
    const auto index = static_cast<size_t>(entry);
    const Label& own = analysis.labels[index];
    if (typed == own)
      return;
    if (typed.value == own.value) {
      labels[index] = typed;
      return changeLabels(field, std::move(labels));
    }
    const auto use = analysis.usageOf(own.value);
    if (use.elsewhere)
      labels.push_back(typed);
    else
      labels[index] = typed;
    if (selection_ && selection_->field == field && selection_->value == own.value)
      selection_->value = typed.value;
    if (use.primary)
      changes = recode(labelArray(field), own.value, typed.value);
  }
  analysis.keepOrder(labels);
  changeLabels(field, std::move(labels), std::move(changes));
}

void ViewerWindow::changeLabels(size_t field,
                                std::optional<std::vector<Label>> labels,
                                TupleChanges values,
                                const QString& message) {
  undo_.push_back({field, std::move(values), std::move(labels), !isWindowModified()});
  if (undo_.size() > kMaxUndo) {
    undo_.erase(undo_.begin());
  }
  auto& edit = undo_.back();
  renderer_.editLabels(field, edit.labels, edit.values, false);
  setWindowModified(true);
  syncBrush();
  if (!message.isEmpty()) {
    notice_->post(message, NoticeKind::Info);
  }
}

void ViewerWindow::moveLabel(size_t field, int from, int to) {
  std::vector<Label> labels = renderer_.fields()[field].analysis.labels;
  const auto count = static_cast<int>(labels.size());
  if (strokeValue_ || !labelsEditable(field) || from < 0 || from >= count || to < 0 ||
      to >= count || from == to) {
    return;
  }
  const Label moved = labels[static_cast<size_t>(from)];
  labels.erase(labels.begin() + from);
  labels.insert(labels.begin() + to, moved);
  changeLabels(field, std::move(labels));
}

void ViewerWindow::mergeLabel(size_t field, double from, double into) {
  const ScalarAnalysis& analysis = renderer_.fields()[field].analysis;
  const int source = labelEntry(analysis, from);
  const int target = labelEntry(analysis, into);
  vtkDataArray* array = labelArray(field);
  if (source < 0 || target < 0 || source == target || !array || !storesValue(array, into)) {
    return;
  }
  const auto use = analysis.usageOf(from);
  if (!use.primary && use.elsewhere)
    return;
  const QString message = QStringLiteral("%1 merged into %2")
                              .arg(labelName(analysis.labels[static_cast<size_t>(source)]),
                                   labelName(analysis.labels[static_cast<size_t>(target)]));
  std::optional<std::vector<Label>> labels;
  if (!use.elsewhere) {
    labels = analysis.labels;
    labels->erase(labels->begin() + source);
  }
  if (selection_ && selection_->field == field && selection_->value == from) {
    selection_->value = into;
  }
  changeLabels(
      field, std::move(labels), use.primary ? recode(array, from, into) : TupleChanges{}, message);
}

void ViewerWindow::removeLabel(size_t field, double value) {
  const ScalarAnalysis& analysis = renderer_.fields()[field].analysis;
  const int entry = labelEntry(analysis, value);
  // A label on the mesh goes by merging it into another.
  if (strokeValue_ || entry < 0 || analysis.usage.count(value) > 0) {
    return;
  }
  std::vector<Label> labels = analysis.labels;
  const QString message =
      QStringLiteral("%1 removed").arg(labelName(labels[static_cast<size_t>(entry)]));
  labels.erase(labels.begin() + entry);
  changeLabels(field, std::move(labels), {}, message);
}

// Beside the legend and level with the label's row, so the labels stay readable under it.
void ViewerWindow::showLabelMenu(size_t tile, int entry, const QRect& row) {
  const std::optional<size_t> shown = renderer_.tiles()[tile].field;
  if (!shown || !labelsEditable(*shown)) {
    return;
  }
  const size_t field = *shown;
  const SceneField& scene = renderer_.fields()[field];
  if (entry < 0 || static_cast<size_t>(entry) >= scene.analysis.labels.size()) {
    return;
  }
  const Label label = scene.analysis.labels[static_cast<size_t>(entry)];
  ColorBarWidget* legend = legends_[tile];
  const QRect legendRect = globalRect(legend);
  const QRect anchor(legendRect.left(), row.top(), legendRect.width(), row.height());
  std::vector<MenuItem> items;
  SearchItem rename;
  rename.text = QStringLiteral("Rename");
  const bool selected =
      annotating() && selection_->field == field && selection_->value == label.value;
  if (selected)
    rename.shortcut = QStringLiteral("F2");
  items.push_back({rename, [legend, entry]() { legend->editLabel(entry, false); }});
  SearchItem color;
  color.text = QStringLiteral("Change color…");
  items.push_back(
      {color, [legend, entry, row]() { legend->showCategoryMenu(entry, row.bottomLeft()); }});
  SearchItem value;
  value.text = QStringLiteral("Change value");
  items.push_back({value, [legend, entry]() { legend->editLabel(entry, true); }});
  if (scene.analysis.usage.count(label.value) == 0) {
    SearchItem remove;
    remove.text = QStringLiteral("Remove");
    if (selected)
      remove.shortcut = QKeySequence(Qt::Key_Backspace).toString(QKeySequence::NativeText);
    items.push_back({remove, [this, field, label]() { removeLabel(field, label.value); }});
  } else if (scene.analysis.labels.size() > 1) {
    SearchItem merge;
    merge.text = QStringLiteral("Merge into…");
    items.push_back({merge, [this, field, label, anchor]() {
                       // The second level: every other label, with its color.
                       const SceneField& current = renderer_.fields()[field];
                       const std::vector<LegendEntry> entries =
                           categoricalEntries(current.lut, current.analysis);
                       std::vector<MenuItem> targets;
                       for (size_t index = 0; index < current.analysis.labels.size(); ++index) {
                         const Label& target = current.analysis.labels[index];
                         if (target.value == label.value || index >= entries.size()) {
                           continue;
                         }
                         SearchItem into;
                         into.text = labelText(target);
                         into.enabled = storesValue(labelArray(field), target.value);
                         into.group = QStringLiteral("Merge %1 into").arg(labelName(label));
                         into.icon = paletteIcon({entries[index].color}, QSize(14, 14));
                         targets.push_back(
                             {into, [this, field, from = label.value, to = target.value]() {
                                mergeLabel(field, from, to);
                              }});
                       }
                       menu_->open(anchor, MenuSide::Beside, std::move(targets));
                     }});
  }
  menu_->open(anchor, MenuSide::Beside, std::move(items));
}

std::optional<ViewerWindow::LabelSelection> ViewerWindow::firstLabel(size_t field) const {
  const auto& scene = renderer_.fields()[field];
  auto* array = labelArray(field);
  const bool background =
      scene.field.name == "label" && scene.field.association == FieldAssociation::Cell;
  std::optional<LabelSelection> fallback;
  for (const auto& label : scene.analysis.labels) {
    if (storesValue(array, label.value)) {
      fallback = LabelSelection{field, label.value};
      if (!background || label.value != 0.0)
        break;
    }
  }
  return fallback;
}

void ViewerWindow::selectLabel(size_t field, int entry) {
  const auto value = categoryValue(renderer_.fields()[field].analysis, entry);
  if (!value || std::isnan(*value) || !labelsEditable(field))
    return;
  if (!storesValue(labelArray(field), *value)) {
    notice_->post(QStringLiteral("This array cannot store the selected value"), NoticeKind::Error);
    return;
  }
  const bool retarget = annotating() && selection_->field != field;
  if (retarget)
    endStroke();
  selection_ = LabelSelection{field, *value};
  if (retarget) {
    brushBar_->setTool(AnnotationTool::Rotate);
    syncBrush();
    return;
  }
  for (size_t i = 0; i < legends_.size(); ++i) {
    const bool selected = renderer_.tiles()[i].field == field;
    legends_[i]->setSelectedLabel(selected ? entry : -1, selected && annotating());
  }
  if (annotating())
    refreshBrushPreview();
}

ColorBarWidget* ViewerWindow::annotationLegend() const {
  if (annotating()) {
    for (size_t i = 0; i < legends_.size(); ++i) {
      const auto& tile = renderer_.tiles()[i];
      if (tile.shown && tile.field == selection_->field)
        return legends_[i];
    }
  }
  return nullptr;
}

void ViewerWindow::beginAnnotation(size_t field) {
  const auto& scene = renderer_.fields()[field];
  if (!selection_ || selection_->field != field ||
      labelEntry(scene.analysis, selection_->value) < 0)
    selection_ = firstLabel(field);
  if (!selection_) {
    notice_->post(QStringLiteral("This array cannot store the selected value"), NoticeKind::Error);
    brushAction_->setChecked(false);
    return;
  }
  brushBar_->setTool(AnnotationTool::Rotate);
  const auto& pane = renderer_.panes().front();
  beforeAnnotation_ = pane.shown;
  // GetPointCells needs reverse links only when starting a session.
  if (auto* pd = vtkPolyData::SafeDownCast(renderer_.getPrimaryMesh()))
    pd->BuildLinks();
  else if (auto* ug = vtkUnstructuredGrid::SafeDownCast(renderer_.getPrimaryMesh()))
    ug->BuildLinks();
  if (std::find(pane.shown.begin(), pane.shown.end(), field) == pane.shown.end()) {
    auto fields = pane.shown.size() > 1 ? pane.shown : std::vector<size_t>{};
    if (fields.size() == pane.tileCount)
      fields.pop_back();
    fields.push_back(field);
    renderer_.showFields(0, fields);
  }
  syncBrush();
}

void ViewerWindow::endAnnotation() {
  if (!annotating())
    return;
  endStroke();
  if (*beforeAnnotation_ != renderer_.panes().front().shown) {
    for (auto* legend : legends_)
      legend->cancelLabelEdit();
    renderer_.showFields(0, *beforeAnnotation_);
  }
  beforeAnnotation_.reset();
  syncBrush();
}

void ViewerWindow::toggleBrush() {
  if (annotating() || !paintable())
    return endAnnotation();
  const Pane& pane = renderer_.panes().front();
  const auto available = [this](size_t field) {
    return labelsEditable(field) && !renderer_.fields()[field].analysis.labels.empty();
  };
  if (selection_ &&
      std::find(pane.shown.begin(), pane.shown.end(), selection_->field) != pane.shown.end() &&
      available(selection_->field))
    return beginAnnotation(selection_->field);
  if (const auto found = std::find_if(pane.shown.begin(), pane.shown.end(), available);
      found != pane.shown.end())
    return beginAnnotation(*found);

  // No category on view. Never replace an unrelated vector or text array named label.
  const ScalarField target{"label", FieldAssociation::Cell};
  std::optional<size_t> field = renderer_.findField(target);
  vtkDataSet* mesh = renderer_.getPrimaryMesh();
  auto* cells = mesh->GetCellData();
  std::vector<Label> initial;
  for (int value = 0; value <= 9; ++value)
    initial.push_back({static_cast<double>(value), {}});
  if (!cells->GetAbstractArray(target.name.c_str())) {
    vtkNew<vtkIntArray> labels;
    labels->SetName(target.name.c_str());
    labels->SetNumberOfTuples(mesh->GetNumberOfCells());
    labels->FillComponent(0, 0.0);
    cells->AddArray(labels);
  }
  if (auto* array = cells->GetArray(target.name.c_str());
      !field && array && array->GetNumberOfComponents() == 1) {
    // A full grid becomes the first page when the new label needs another tile.
    if (pane.fields.size() == kMaxTiles && exploded(0))
      paneUi_.front().page = 1;
    field = renderer_.addField(target, std::move(initial));
    if (!paneUi_.front().pager) {
      paneUi_.front().pager = makePager(size_t{0});
      syncLayoutMetrics();
    }
  } else if (field && labelArray(*field) && !renderer_.fields()[*field].analysis.categorical) {
    renderer_.setLabels(*field, std::move(initial));
  }
  if (field && available(*field))
    return beginAnnotation(*field);

  brushAction_->setChecked(false);
  notice_->post(
      QStringLiteral("The existing label array cannot be painted. Choose a categorical field."),
      NoticeKind::Error);
}

void ViewerWindow::undoLabels() {
  if (undo_.empty() || strokeValue_) {
    return;
  }
  LabelEdit edit = std::move(undo_.back());
  undo_.pop_back();
  renderer_.editLabels(edit.field, edit.labels, edit.values, true);
  setWindowModified(!edit.wasClean);
  syncBrush();
}

void ViewerWindow::syncEditActions() {
  for (QAction* key : brushKeys_)
    key->setEnabled(annotating());
  undoKey_->setEnabled(!undo_.empty());
  save_->setEnabled(isWindowModified() || resultMesh_);
  saveAs_->setEnabled(save_->isEnabled() || annotating());
  brushAction_->setChecked(annotating());
}

bool ViewerWindow::painting() const {
  return annotating() && brushBar_->tool() != AnnotationTool::Rotate;
}

bool ViewerWindow::updateTool() {
  vtkWidget_->setCursor(painting() ? makeBrushCursor() : sceneCursor());
  if (painting())
    hideProbe();
  return refreshBrushPreview();
}

void ViewerWindow::updateBorders() {
  auto* array = labelArray(selection_->field);
  const auto source = std::make_pair(selection_->field, array ? array->GetMTime() : 0);
  if (!regionBorders_) {
    regionBorders_ = std::make_unique<RegionBorders>(renderer_.getPrimaryMesh());
  } else if (source == borderSource_) {
    return;
  }
  regionBorders_->update(array, renderer_.fields()[selection_->field].field.association);
  borderSource_ = source;
}

void ViewerWindow::syncBrush() {
  if (selection_ &&
      labelEntry(renderer_.fields()[selection_->field].analysis, selection_->value) < 0) {
    selection_ = annotating() ? firstLabel(selection_->field) : std::nullopt;
    brushBar_->setTool(AnnotationTool::Rotate);
    if (!selection_)
      beforeAnnotation_.reset();
  }
  syncEditActions();
  brushBar_->setVisible(annotating());
  explodeAction_->setText(annotating() ? QStringLiteral("Cycle comparisons")
                                       : QStringLiteral("Exploded view"));
  const bool outline = annotating() && renderer_.panes().front().shown.size() > 1;
  if (outline)
    updateBorders();
  renderer_.setOutline(outline ? regionBorders_->lines() : nullptr,
                       annotating() ? std::optional<size_t>(selection_->field) : std::nullopt);
  panesChanged();
  if (!updateTool())
    renderer_.context.window->Render();
}

std::optional<double> ViewerWindow::brushValue(Qt::MouseButton button) const {
  auto* array = annotating() ? labelArray(selection_->field) : nullptr;
  if (!array)
    return std::nullopt;
  if (brushBar_->tool(button) != AnnotationTool::Erase)
    return selection_->value;
  const int type = array->GetDataType();
  return type == VTK_FLOAT || type == VTK_DOUBLE ? std::numeric_limits<double>::quiet_NaN() : 0.0;
}

bool ViewerWindow::handleBrushPointer(QMouseEvent* event) {
  if (strokeValue_ && strokeReleaseMissed(event->type(), event->button(), event->buttons())) {
    endStroke();
  }
  const QPointF pos = mouseLocalPos(event);
  switch (event->type()) {
  case QEvent::MouseButtonPress:
    if (strokeValue_) {
      return true; // another button during a stroke
    }
    // Off the mesh, with another button or with a modifier held, a drag moves the camera.
    if (!painting() || (event->button() != Qt::LeftButton && event->button() != Qt::RightButton) ||
        event->modifiers() != Qt::NoModifier || event->buttons() != event->button())
      return false;
    if (auto ids = brushCells(pos); !ids.empty()) {
      strokeValue_ = brushValue(event->button());
      clearBrushPreview();
      if (!strokeValue_)
        return false;
      paintCells(ids);
      return true;
    }
    return false;
  case QEvent::MouseMove:
    if (strokeValue_) {
      paintCells(brushCells(pos));
      return true;
    }
    return false;
  case QEvent::MouseButtonRelease:
    if (!strokeValue_) {
      return false;
    }
    if (event->buttons() == Qt::NoButton) {
      endStroke();
    }
    return true;
  default:
    return false;
  }
}

std::vector<vtkIdType> ViewerWindow::brushCells(const QPointF& pos) {
  // Any tile of the file aims the brush: they draw the same mesh.
  const std::array<double, 2> display = displayPoint(vtkWidget_, pos);
  const std::optional<ProbeHit> hit = renderer_.probe(display[0], display[1]);
  if (!hit || hit->mesh != 0) {
    return {};
  }
  return growCells(renderer_.getPrimaryMesh(), hit->cell, brushRings_);
}

void ViewerWindow::paintCells(const std::vector<vtkIdType>& ids) {
  auto* array = labelArray(selection_->field);
  if (!array)
    return;
  const auto association = renderer_.fields()[selection_->field].field.association;
  if (!paintLabels(renderer_.getPrimaryMesh(), array, association, ids, *strokeValue_, stroke_))
    return;
  if (renderer_.panes().front().shown.size() > 1)
    updateBorders();
  renderer_.context.window->Render();
}

void ViewerWindow::endStroke() {
  const auto value = std::exchange(strokeValue_, std::nullopt);
  if (!value || stroke_.empty())
    return;
  const auto& analysis = renderer_.fields()[selection_->field].analysis;
  std::optional<std::vector<Label>> labels;
  // An integer field can acquire a new category on the first erase.
  if (*value == 0.0 && labelEntry(analysis, 0.0) < 0) {
    labels = analysis.labels;
    labels->push_back({0.0, {}});
    analysis.keepOrder(*labels);
  }
  changeLabels(selection_->field, std::move(labels), std::exchange(stroke_, {}));
}

bool ViewerWindow::updateBrushPreview(const QPointF& pos) {
  vtkDataSet* mesh = renderer_.getPrimaryMesh();
  const auto value = brushValue(Qt::LeftButton);
  if (!mesh || !value)
    return clearBrushPreview();
  const auto ids = brushCells(pos);
  if (ids.empty())
    return clearBrushPreview();
  auto idList = vtkSmartPointer<vtkIdList>::New();
  idList->SetNumberOfIds(static_cast<vtkIdType>(ids.size()));
  for (size_t i = 0; i < ids.size(); ++i) {
    idList->SetId(static_cast<vtkIdType>(i), ids[i]);
  }
  auto extract = vtkSmartPointer<vtkExtractCells>::New();
  extract->SetInputData(mesh);
  extract->SetCellList(idList);
  extract->Update();
  if (!previewActor_) {
    previewActor_ = vtkSmartPointer<vtkActor>::New();
    auto mapper = vtkSmartPointer<vtkDataSetMapper>::New();
    mapper->ScalarVisibilityOff();
    // The offset mode is global and shifts the mesh as much as the preview, so only the
    // preview's own extra offset toward the camera keeps it from z-fighting the mesh.
    vtkMapper::SetResolveCoincidentTopologyToPolygonOffset();
    mapper->SetRelativeCoincidentTopologyPolygonOffsetParameters(-1.0, -6.0);
    previewActor_->SetMapper(mapper);
    previewActor_->PickableOff();
    previewActor_->GetProperty()->SetOpacity(0.5);
    previewActor_->GetProperty()->SetLighting(false);
    // In every tile of the file, where the brush is aimed by their values.
    const Pane& pane = renderer_.panes().front();
    for (size_t tile = pane.firstTile; tile < pane.firstTile + pane.tileCount; ++tile) {
      renderer_.tiles()[tile].renderer->AddActor(previewActor_);
    }
  }
  vtkDataSetMapper::SafeDownCast(previewActor_->GetMapper())->SetInputData(extract->GetOutput());
  double rgb[3];
  renderer_.fields()[selection_->field].lut->GetColor(*value, rgb);
  previewActor_->GetProperty()->SetColor(rgb);
  previewActor_->VisibilityOn();
  renderer_.context.window->Render();
  return true;
}

bool ViewerWindow::refreshBrushPreview() {
  const QPoint pos = vtkWidget_->mapFromGlobal(QCursor::pos());
  if (painting() && !strokeValue_ && vtkWidget_->rect().contains(pos) &&
      !vtkWidget_->childAt(pos)) {
    return updateBrushPreview(pos);
  }
  return clearBrushPreview();
}

bool ViewerWindow::clearBrushPreview() {
  if (previewActor_ && previewActor_->GetVisibility()) {
    previewActor_->VisibilityOff();
    if (renderer_.context.window) {
      renderer_.context.window->Render();
      return true;
    }
  }
  return false;
}

void ViewerWindow::setBrushRings(int rings) {
  brushRings_ = std::clamp(rings, 0, BrushBar::kMaxRings);
  brushBar_->setRings(brushRings_);
  refreshBrushPreview();
}

QString ViewerWindow::inPlacePath() const {
  if ((load_.usedReader && !resultMesh_) || windowFilePath().isEmpty() ||
      load_.meshes.groups.size() != 1 || load_.meshes.groups.front().partIndices.size() != 1) {
    return {};
  }
  const QFileInfo file(windowFilePath());
  const QString suffix = file.suffix().toLower();
  vtkDataSet* mesh = renderer_.getPrimaryMesh();
  const bool writable =
      suffix == QStringLiteral("vtk") ||
      (suffix == QStringLiteral("vtp") && vtkPolyData::SafeDownCast(mesh)) ||
      (suffix == QStringLiteral("vtu") && vtkUnstructuredGrid::SafeDownCast(mesh));
  return writable && file.isFile() ? file.absoluteFilePath() : QString();
}

vtkDataSet* ViewerWindow::activeMesh() const {
  const auto& meshes = renderer_.panes()[activePane_].meshes;
  return meshes.size() == 1 ? load_.meshes.meshes[meshes.front()].GetPointer() : nullptr;
}

vtkSmartPointer<vtkDataSet> ViewerWindow::extensionInput() {
  auto* mesh = activeMesh();
  if (!mesh || !playbackBar_ || mesh != load_.meshes.meshes[load_.temporalMesh])
    return mesh;

  playOrPause(false);
  return readWholeFrame();
}

vtkSmartPointer<vtkDataSet> ViewerWindow::readWholeFrame() {
  vtkDataSet* mesh = load_.meshes.meshes[load_.temporalMesh];
  auto frame = vtkSmartPointer<vtkDataSet>::Take(mesh->NewInstance());
  frame->CopyStructure(mesh);
  std::vector<std::string> names;
  for (size_t field : temporalFields_)
    names.push_back(renderer_.fields()[field].field.name);
  for (const auto& field : vectorFields_)
    names.push_back(field.name);
  temporal_->setActiveArrays(names);
  const bool ok = temporal_->readStepInto(currentPlaybackStep_, frame);
  temporal_->setActiveArrays(streamed_);
  return ok ? frame : nullptr;
}

void ViewerWindow::applyResult(vtkDataSet* mesh, const ScalarField& field, const QString& name) {
  const size_t index = renderer_.panes()[activePane_].meshes.front();
  if (resultMesh_ && *resultMesh_ != index && isWindowModified() && !saveMesh(SaveMode::InPlace))
    return;

  // A transform consumes one frame. Playback must never overwrite its result.
  if (temporal_ && index == load_.temporalMesh) {
    temporal_.reset();
    load_.temporal.reset();
  }
  if (!clearPanes())
    return;

  resultMesh_ = index;
  auto& files = load_.meshes;
  files.meshes[index] = mesh;
  codeTextArrays(rawMeshPointers(files.meshes));
  files.names[index] = (name + ".vtk").toStdString();
  files.groups[activePane_].name = files.names[index];
  files.partNames[index] = files.names[index];
  setWindowFilePath({});
  setupWindowTitle();
  setWindowModified(true);
  save_->setText("Save result");
  saveAs_->setText("Save result as…");
  rebuildPanes(field);
}

void ViewerWindow::chooseSegmentation() {
  const std::string& opened =
      load_.volumes.empty() ? load_.meshes.names.front() : load_.volumes.front().path;
  const QString path = QFileDialog::getOpenFileName(this,
                                                    QStringLiteral("Add segmentation"),
                                                    QFileInfo(overlay::fromView(opened)).path(),
                                                    QStringLiteral("NIfTI (*.nii *.nii.gz)"));
  if (!path.isEmpty())
    addSegmentation(path);
}

void ViewerWindow::addSegmentation(const QString& path) {
  if (isWindowModified()) {
    notice_->post(QStringLiteral("Save your changes before adding a segmentation"),
                  NoticeKind::Error,
                  QStringLiteral("Save"),
                  [this]() { saveMesh(SaveMode::InPlace); });
    return;
  }
  QApplication::setOverrideCursor(Qt::WaitCursor);
  const auto restoreCursor = qScopeGuard(&QApplication::restoreOverrideCursor);
  const std::string file = path.toStdString();
  auto parsed = parser::nifti(file);
  if (!parsed.volume || parsed.volume->kind != VolumeKind::Labels) {
    notice_->post(QFileInfo(path).fileName() + QStringLiteral(" is not a segmentation"),
                  NoticeKind::Error);
    return;
  }

  if (!clearPanes())
    return;
  appendFile(load_, file, std::move(parsed));
  if (!volumeScene_)
    addCompanionVolume(load_);
  overlayGroups(load_.meshes);
  setupWindowTitle();
  activePane_ = 0;
  colorParts();
  if (volumeScene_) {
    volumeScene_->setLabels(load_.volumes, partColors_);
    fillAction_->setEnabled(volumeScene_->hasLabels());
  } else {
    buildSliceViews();
  }
  rebuildPanes({});
  refreshSliceViews();
}

bool ViewerWindow::clearPanes() {
  // The panes to come list the fields they find on the mesh.
  vtkSmartPointer<vtkDataSet> frame;
  if (playbackBar_ && temporal_) {
    frame = readWholeFrame();
    if (!frame) {
      const QFileInfo file(overlay::fromView(load_.meshes.names[load_.temporalMesh]));
      notice_->post(QStringLiteral("Could not read the current frame of ") + file.fileName(),
                    NoticeKind::Error);
      return false;
    }
  }

  endStroke();
  selection_.reset();
  beforeAnnotation_.reset();
  menu_->dismiss();
  palette_->dismiss();
  unpin();
  hideProbe();
  previewActor_ = nullptr;
  regionBorders_.reset();
  undo_.clear();

  for (auto& ui : paneUi_) {
    delete ui.label;
    if (ui.pager && ui.pager->parentWidget() == vtkWidget_)
      delete ui.pager;
  }
  paneUi_.clear();
  qDeleteAll(legends_);
  legends_.clear();

  if (frame)
    load_.meshes.meshes[load_.temporalMesh]->ShallowCopy(frame);
  delete playbackBar_;
  playbackBar_ = nullptr;
  playTimer_ = traceTimer_ = nullptr;
  temporalFields_.clear();
  sampledFields_.clear();
  streamed_.clear();
  return true;
}

void ViewerWindow::rebuildPanes(const ScalarField& field) {
  vtkSmartPointer<vtkCamera> camera =
      renderer_.cameraTouched() ? renderer_.getRenderer()->GetActiveCamera() : nullptr;
  setupPanes(field);
  syncLayoutMetrics();
  if (camera)
    renderer_.getRenderer()->GetActiveCamera()->DeepCopy(camera);
  if (paneUi_.size() < 2) {
    delete linkAction_;
    linkAction_ = nullptr;
  } else if (linkAction_) {
    linkAction_->setChecked(renderer_.fieldsLinked());
  }
  syncVectors();
  syncPaintable();
  syncBrush();
  showFrame(currentPlaybackStep_);
  restartTrace();
  vtkWidget_->setFocus();
}

void ViewerWindow::syncPaintable() {
  const bool enabled = paintable();
  brushAction_->setEnabled(enabled);
  brushAction_->setToolTip(enabled ? railToolTip(brushAction_)
                           : playbackBar_
                               ? QStringLiteral("Annotation is unavailable during playback")
                               : QStringLiteral("Annotation needs a single file"));
}

bool ViewerWindow::saveMesh(SaveMode mode) {
  endStroke();
  vtkDataSet* mesh =
      resultMesh_ ? load_.meshes.meshes[*resultMesh_].GetPointer() : renderer_.getPrimaryMesh();
  if (!mesh) {
    return false;
  }
  auto* pd = vtkPolyData::SafeDownCast(mesh);
  auto* ug = vtkUnstructuredGrid::SafeDownCast(mesh);
  if (!pd && !ug && !resultMesh_) {
    notice_->post(QStringLiteral("Only polydata and unstructured grids can be saved"),
                  NoticeKind::Error);
    return false;
  }

  QString path = mode == SaveMode::InPlace ? inPlacePath() : QString();
  if (!path.isEmpty()) {
    QSettings settings(QSettings::defaultFormat(), QSettings::UserScope, "vv", "vv");
    const QString key = QStringLiteral("annotation/confirmReplace");
    if (!resultMesh_ && settings.value(key, true).toBool()) {
      bool skip = false;
      if (ask(this,
              QStringLiteral("Replace the original mesh?"),
              QDir::toNativeSeparators(path),
              QStringLiteral("Replace"),
              {},
              &skip) != Answer::Primary)
        return false;
      if (skip)
        settings.setValue(key, false);
    }
  } else if (resultMesh_) {
    path = QFileDialog::getSaveFileName(this,
                                        QStringLiteral("Save result"),
                                        overlay::fromView(load_.meshes.names[*resultMesh_]),
                                        QStringLiteral("VTK mesh (*.vtk)"));
  } else {
    const bool poly = pd != nullptr;
    QString suggested;
    if (!load_.meshes.names.empty()) {
      QFileInfo fi(overlay::fromView(load_.meshes.names.front()));
      suggested =
          fi.dir().filePath(fi.completeBaseName() + (poly ? QStringLiteral(".labeled.vtp")
                                                          : QStringLiteral(".labeled.vtu")));
    }
    const QString filter = poly ? QStringLiteral("VTK PolyData (*.vtp)")
                                : QStringLiteral("VTK UnstructuredGrid (*.vtu)");
    path = QFileDialog::getSaveFileName(this, "Save labels", suggested, filter);
  }
  if (path.isEmpty())
    return false;

  QString format = QFileInfo(path).suffix().toLower();
  if (format != QStringLiteral("vtk") && format != QStringLiteral("vtp") &&
      format != QStringLiteral("vtu")) {
    format = resultMesh_ ? QStringLiteral("vtk")
             : pd        ? QStringLiteral("vtp")
                         : QStringLiteral("vtu");
  }
  if (!writeMesh(mesh, format, path)) {
    notice_->post(QStringLiteral("Could not write ") + QDir::toNativeSeparators(path),
                  NoticeKind::Error,
                  QStringLiteral("Save as…"),
                  [this]() { saveMesh(SaveMode::NewFile); });
    return false;
  }
  if (resultMesh_) {
    load_.meshes.names[*resultMesh_] = path.toStdString();
    setWindowFilePath(path);
    setupWindowTitle();
  }
  for (auto& edit : undo_)
    edit.wasClean = false;
  setWindowModified(false);
  syncBrush(); // the legends' Save goes
  notice_->post(QStringLiteral("Saved ") + QDir::toNativeSeparators(path), NoticeKind::Info);
  return true;
}

void ViewerWindow::closeEvent(QCloseEvent* event) {
  endStroke();
  if (isWindowModified()) {
    const Answer answer =
        ask(this,
            resultMesh_ ? QStringLiteral("Save this result before closing?")
                        : QStringLiteral("Save label changes before closing?"),
            resultMesh_ ? QString() : QStringLiteral("Labels you don't save are lost."),
            QStringLiteral("Save"),
            QStringLiteral("Discard"));
    if (answer != Answer::Other && (answer != Answer::Primary || !saveMesh(SaveMode::InPlace))) {
      event->ignore();
      return;
    }
  }
  QMainWindow::closeEvent(event);
}

std::optional<size_t> ViewerWindow::paneAt(const QPointF& pos) const {
  const std::array<double, 2> display = displayPoint(vtkWidget_, pos);
  return renderer_.paneAt(display[0], display[1]);
}

void ViewerWindow::setActivePane(size_t pane) {
  if (pane == activePane_ || pane >= paneUi_.size()) {
    return;
  }
  activePane_ = pane;
  for (size_t index = 0; index < paneUi_.size(); ++index) {
    syncPager(index);
  }
  syncColorPanel();
}

namespace {
int pageCount(const Pane& pane) {
  return static_cast<int>((pane.fields.size() + kMaxTiles - 1) / kMaxTiles);
}
} // namespace

void ViewerWindow::stepPane(size_t pane, int step) {
  if (annotating())
    return;
  const Pane& target = renderer_.panes()[pane];
  if (const int page = paneUi_[pane].page) {
    const int pages = pageCount(target);
    showPage(pane, (page - 1 + step + pages) % pages + 1);
    return;
  }
  // Several fields are a set chosen from the list, with no next one.
  if (target.shown.size() > 1) {
    return;
  }
  // Plain geometry, then each field, wrapping both ways.
  const int count = static_cast<int>(target.fields.size()) + 1;
  const int position = ((shownPosition(target) + 1 + step) % count + count) % count;
  showFields(pane,
             position == 0 ? std::vector<size_t>{}
                           : std::vector<size_t>{target.fields[static_cast<size_t>(position) - 1]});
}

bool ViewerWindow::exploded(size_t pane) const {
  const Pane& target = renderer_.panes()[pane];
  return paneUi_[pane].page || target.shown.size() == target.fields.size();
}

void ViewerWindow::cycleComparisons() {
  const Pane& pane = renderer_.panes().front();
  constexpr size_t maxComparisons = 3;
  const size_t count = pane.shown.size() % std::min(pane.fields.size(), maxComparisons + 1);
  std::vector<size_t> fields{selection_->field};
  for (const auto* choices : {&pane.shown, &std::as_const(*beforeAnnotation_), &pane.fields}) {
    for (size_t field : *choices) {
      if (fields.size() > count)
        break;
      if (std::find(fields.begin(), fields.end(), field) == fields.end())
        fields.push_back(field);
    }
  }
  showFields(0, fields);
}

void ViewerWindow::explode(size_t pane) {
  const Pane& target = renderer_.panes()[pane];
  if (target.fields.size() < 2)
    return;
  if (exploded(pane))
    showFields(pane, {target.shown.front()});
  else
    showPage(pane, 1);
}

void ViewerWindow::showPage(size_t pane, int page) {
  const auto& fields = renderer_.panes()[pane].fields;
  const size_t start = static_cast<size_t>(page - 1) * kMaxTiles;
  const auto begin = fields.begin() + static_cast<std::ptrdiff_t>(start);
  const auto end =
      fields.begin() + static_cast<std::ptrdiff_t>(std::min(fields.size(), start + kMaxTiles));
  showFields(pane, {begin, end}, fields.size() > kMaxTiles ? page : 0);
}

void ViewerWindow::showFields(size_t pane, const std::vector<size_t>& fields, int page) {
  endStroke();
  // A draft belongs to the field that opened it, not to the next occupant of its tile.
  for (auto* legend : legends_)
    legend->cancelLabelEdit();
  setActivePane(pane);
  renderer_.showFields(pane, fields);
  const auto& panes = renderer_.panes();
  if (annotating()) {
    // Comparisons are temporary. Preserve the page we will return to.
    const auto& shown = panes.front().shown;
    if (std::find(shown.begin(), shown.end(), selection_->field) == shown.end()) {
      beforeAnnotation_.reset();
      paneUi_.front().page = 0;
    }
    syncBrush();
    return;
  }
  for (size_t i = 0; i < panes.size(); ++i) {
    if (i != pane && !renderer_.fieldsLinked())
      continue;
    // A linked file with none of the requested fields kept its tiles and its page.
    const auto& shown = panes[i].shown;
    if (!shown.empty() && std::find(fields.begin(), fields.end(), shown.front()) == fields.end())
      continue;
    paneUi_[i].page = page && panes[i].fields == panes[pane].fields ? page : 0;
  }
  panesChanged();
}

void ViewerWindow::moveTile(size_t tile, const QPoint& pos) {
  const Tile& moved = renderer_.tiles()[tile];
  const std::array<double, 2> display = displayPoint(vtkWidget_, pos);
  const int* size = vtkWidget_->renderWindow()->GetSize();
  const double x = display[0] / std::max(1, size[0]);
  const double y = display[1] / std::max(1, size[1]);
  std::vector<size_t> fields = renderer_.panes()[moved.pane].shown;
  const size_t first = renderer_.panes()[moved.pane].firstTile;
  for (size_t other = first; other < first + fields.size(); ++other) {
    const double* viewport = renderer_.tiles()[other].viewport;
    if (other != tile && x >= viewport[0] && x < viewport[2] && y >= viewport[1] &&
        y < viewport[3]) {
      std::swap(fields[tile - first], fields[other - first]);
      showFields(moved.pane, fields);
      return;
    }
  }
}

void ViewerWindow::showPaneMenu(size_t pane, const QPoint& globalPos) {
  if (!linkAction_ && !paneUi_[pane].pager) {
    return;
  }
  setActivePane(pane);
  std::vector<MenuItem> items;
  if (paneUi_[pane].pager) {
    items.push_back(actionItem(fieldsAction_));
    items.push_back(actionItem(explodeAction_));
  }
  if (linkAction_)
    items.push_back(actionItem(linkAction_));
  menu_->openAt(globalPos, std::move(items));
}

void ViewerWindow::panesChanged() {
  streamShownFields();
  for (size_t tile = 0; tile < legends_.size(); ++tile) {
    syncLegend(tile);
  }
  for (size_t pane = 0; pane < paneUi_.size(); ++pane) {
    syncPager(pane);
  }
  syncColorPanel();
  layoutOverlays();
  refreshProbe();
  if (tracedField() != traced_) {
    restartTrace();
  }
}

void ViewerWindow::fieldChanged(size_t field) {
  for (size_t tile = 0; tile < legends_.size(); ++tile) {
    if (renderer_.tiles()[tile].field == field) {
      syncLegend(tile);
    }
  }
  // A cyclic map makes the field "cyclic" on its legends, the pagers and the field list.
  for (size_t pane = 0; pane < paneUi_.size(); ++pane) {
    syncPager(pane);
  }
  if (colorField() == field) {
    syncColorPanel();
  }
  refreshProbe(); // the card's swatch
}

void ViewerWindow::syncPager(size_t index) {
  ScalarPager* pager = paneUi_[index].pager;
  if (!pager) {
    return;
  }
  const Pane& pane = renderer_.panes()[index];
  pager->setActive(paneUi_.size() > 1 && index == activePane_);
  pager->setExploded(exploded(index), pane.fields.size() > 1);
  const int page = paneUi_[index].page;
  if (!page && pane.shown.size() <= 1) {
    const int position = shownPosition(pane);
    const SearchItem item = fieldItem(index, position);
    pager->setPage(item.text, item.detail, position + 1, static_cast<int>(pane.fields.size()));
    return;
  }
  QStringList names;
  for (const size_t field : pane.shown) {
    names << overlay::fromView(renderer_.fields()[field].field.name);
  }
  pager->setPage(
      page ? QStringLiteral("Field page")
           : QStringLiteral("%1 fields of %2").arg(pane.shown.size()).arg(pane.fields.size()),
      names.join(QStringLiteral(", ")),
      page,
      page ? pageCount(pane) : 0);
}

void ViewerWindow::syncLegend(size_t index) {
  const Tile& tile = renderer_.tiles()[index];
  ColorBarWidget* legend = legends_[index];
  const bool show = tile.shown && tile.field;
  legend->setVisible(show);
  if (!show) {
    return;
  }
  const size_t shown = *tile.field;
  const SceneField& field = renderer_.fields()[shown];
  // A tile among others keeps its line short, and can be moved and taken off.
  const bool single = renderer_.panes()[tile.pane].shown.size() <= 1;
  legend->setArrangeable(!single);
  // The legend edits labels even when the bar handles Undo and Save.
  const bool editable = labelsEditable(shown);
  legend->setEditable(
      editable
          ? [this, shown](int entry, const QString& text) { return checkLabel(shown, entry, text); }
          : std::function<LabelCheck(int, const QString&)>());
  const int selected = editable && selection_ && selection_->field == shown
                           ? labelEntry(field.analysis, selection_->value)
                           : -1;
  legend->setSelectedLabel(selected, annotating() && selected >= 0);
  legend->setUnsaved(editable && !annotating() && !undo_.empty(),
                     editable && !annotating() && isWindowModified());
  legend->setTitle(overlay::fromView(field.field.name));
  legend->setSubtitle(legendSubtitle(
      single ? std::optional<FieldAssociation>(field.field.association) : std::nullopt,
      field.analysis));
  legend->setRange(field.globalRange[0], field.globalRange[1]);
  legend->setColormap(field.analysis.colormap);
  if (field.analysis.categorical) {
    auto entries = categoricalEntries(field.lut, field.analysis);
    if (annotating() && selected >= 0) {
      assignShortcuts(entries, field.analysis.labels);
      QString title = overlay::fromView(field.field.name);
      if (load_.meshes.meshes.size() > 1)
        title = QStringLiteral("Part 1 · ") + title;
      brushBar_->setTarget(title, renderer_.panes()[tile.pane].fields.size() > 1, !single);
    }
    legend->setCategorical(std::move(entries));
    legend->setPalettes(paletteOptions(field.analysis), paletteId(field.analysis.coloring));
  } else {
    legend->clearCategorical();
    legend->setClipRange(field.clipRange[0], field.clipRange[1]);
  }
}

void ViewerWindow::syncLayoutMetrics() {
  LayoutMetrics metrics;
  metrics.pixelRatio = vtkWidget_->devicePixelRatioF();
  if (playbackBar_) {
    const QRect bar = playbackBarGeometry(vtkWidget_->size(), *playbackBar_, kOverlayMargin);
    metrics.bottomInset = vtkWidget_->height() - bar.top() + kOverlayGap;
  }
  const auto capsule = std::find_if(paneUi_.begin(), paneUi_.end(), [this](const PaneUi& ui) {
    return ui.pager && ui.pager->parentWidget() == vtkWidget_;
  });
  if (capsule != paneUi_.end()) {
    metrics.pagerStrip = capsule->pager->sizeHint().height() + kOverlayMargin + kOverlayGap;
  }
  renderer_.setLayoutMetrics(metrics);
}

void ViewerWindow::streamShownFields() {
  if (!playbackBar_) {
    return;
  }
  std::vector<std::string> names;
  std::set<size_t> fields;
  for (const Tile& tile : renderer_.tiles()) {
    const std::vector<size_t>& meshes = renderer_.panes()[tile.pane].meshes;
    if (!tile.field || temporalFields_.count(*tile.field) == 0 ||
        std::find(meshes.begin(), meshes.end(), load_.temporalMesh) == meshes.end()) {
      continue;
    }
    fields.insert(*tile.field);
    const std::string& name = renderer_.fields()[*tile.field].field.name;
    if (std::find(names.begin(), names.end(), name) == names.end()) {
      names.push_back(name);
    }
  }
  const bool selectionChanged = names != streamed_;
  if (selectionChanged) {
    streamed_ = std::move(names);
    temporal_->setActiveArrays(streamed_);
  }
  bool sampledFrames = false;
  for (size_t index : fields) {
    const SceneField& field = renderer_.fields()[index];
    if ((options_.fixedRange && !field.analysis.categorical) ||
        !sampledFields_.insert(index).second) {
      continue;
    }
    sampledFrames = true;
    double sampled[2];
    if (!temporal_->sampledScalarRange(field.field, sampled)) {
      continue;
    }
    // Keep static values in the shared scale and preserve bounds already edited in another pane.
    const double lo = std::min(field.globalRange[0], sampled[0]);
    const double hi = std::max(field.globalRange[1], sampled[1]);
    if (lo != field.globalRange[0] || hi != field.globalRange[1]) {
      const double clipLo = field.clipRange[0] == field.globalRange[0] ? lo : field.clipRange[0];
      const double clipHi = field.clipRange[1] == field.globalRange[1] ? hi : field.clipRange[1];
      renderer_.setFieldRange(index, lo, hi);
      if (clipLo != lo || clipHi != hi) {
        renderer_.setClipRange(index, clipLo, clipHi);
      }
    }
  }
  if (selectionChanged || sampledFrames) {
    temporal_->readStepInto(currentPlaybackStep_, load_.meshes.meshes[load_.temporalMesh]);
    renderer_.refreshAfterDataChange(load_.temporalMesh);
  }
}

int ViewerWindow::shownPosition(const Pane& pane) {
  if (pane.shown.empty()) {
    return -1;
  }
  return static_cast<int>(std::distance(
      pane.fields.begin(), std::find(pane.fields.begin(), pane.fields.end(), pane.shown.front())));
}

SearchItem ViewerWindow::fieldItem(size_t index, int position) const {
  const Pane& pane = renderer_.panes()[index];
  SearchItem item;
  if (position < 0) {
    item.text = QStringLiteral("Geometry");
    item.detail = QStringLiteral("Part colors");
    item.current = pane.shown.empty();
    return item;
  }
  const size_t field = pane.fields[static_cast<size_t>(position)];
  const SceneField& scene = renderer_.fields()[field];
  item.text = overlay::fromView(scene.field.name);
  item.detail = legendSubtitle(scene.field.association, scene.analysis);
  item.current = std::find(pane.shown.begin(), pane.shown.end(), field) != pane.shown.end();
  return item;
}

// Every field of the pane with a box: the name shows that field alone, the box adds its
// tile to the ones shown or takes it off, and the view follows while the list stays open.
void ViewerWindow::openFieldList(size_t index) {
  const ScalarPager* pager = paneUi_[index].pager;
  if (!pager) {
    return;
  }
  setActivePane(index);
  hideProbe();
  const Pane& pane = renderer_.panes()[index];
  std::vector<MenuItem> rows;
  SearchItem geometry = fieldItem(index, -1);
  if (annotating()) {
    geometry.text = "No comparison";
    geometry.detail.clear();
  }
  geometry.current = false; // no checked box says so, and keeps saying so as boxes change
  const auto select = [this, index](std::vector<size_t> fields) {
    if (annotating())
      fields.insert(fields.begin(), selection_->field);
    showFields(index, fields);
  };
  rows.push_back({geometry, [select]() { select({}); }});
  for (size_t position = 0; position < pane.fields.size(); ++position) {
    const size_t field = pane.fields[position];
    SearchItem row = fieldItem(index, static_cast<int>(position));
    if (annotating() && field == selection_->field) {
      row.enabled = false;
      row.detail = "Annotating";
      rows.push_back({row, {}});
      continue;
    }
    row.checked = std::exchange(row.current, false);
    rows.push_back({row,
                    [select, field]() { select({field}); },
                    [this, index, field]() {
                      const Pane& target = renderer_.panes()[index];
                      std::vector<size_t> shown = target.shown;
                      const auto at = std::find(shown.begin(), shown.end(), field);
                      if (at != shown.end()) {
                        shown.erase(at);
                      } else if (shown.size() < target.tileCount) {
                        shown.push_back(field);
                      } else {
                        notice_->post(
                            QStringLiteral("A file shows %1 fields at most").arg(kMaxTiles),
                            NoticeKind::Info);
                        return false;
                      }
                      showFields(index, shown);
                      const std::vector<size_t>& now = renderer_.panes()[index].shown;
                      return std::find(now.begin(), now.end(), field) != now.end();
                    }});
  }
  menu_->open(annotating() ? brushBar_->compareAnchor() : globalRect(pager),
              MenuSide::Over,
              std::move(rows),
              annotating() ? QStringLiteral("Compare fields") : QStringLiteral("Search fields"));
  menu_->offerMatches(QStringLiteral("Show only these %1"),
                      static_cast<int>(pane.tileCount) - (annotating() ? 1 : 0),
                      [this, index, select](const std::vector<int>& chosen) {
                        const Pane& target = renderer_.panes()[index];
                        std::vector<size_t> fields;
                        for (const int row : chosen) {
                          fields.push_back(target.fields[static_cast<size_t>(row) - 1]);
                        }
                        select(std::move(fields));
                      });
}

void ViewerWindow::togglePalette() {
  if (palette_->isVisible()) {
    palette_->dismiss();
    return;
  }
  menu_->dismiss();
  hideProbe();
  palette_->open(paletteItems());
}

std::vector<MenuItem> ViewerWindow::paletteItems() {
  std::vector<MenuItem> items;
  const Pane& pane = renderer_.panes()[activePane_];
  for (int position = -1; !pane.fields.empty() && position < static_cast<int>(pane.fields.size());
       ++position) {
    SearchItem row = fieldItem(activePane_, position);
    row.group = QStringLiteral("Fields");
    std::vector<size_t> fields;
    if (position >= 0) {
      fields.push_back(pane.fields[static_cast<size_t>(position)]);
    }
    items.push_back({row, [this, active = activePane_, fields]() { showFields(active, fields); }});
  }
  const std::optional<size_t> field = colorField();
  if (field && renderer_.fields()[*field].analysis.categorical) {
    const ScalarAnalysis& analysis = renderer_.fields()[*field].analysis;
    const QString current = paletteId(analysis.coloring);
    for (const PaletteOption& palette : paletteOptions(analysis)) {
      SearchItem row;
      row.text = palette.label;
      row.detail = palette.detail;
      row.current = palette.id == current;
      row.group = QStringLiteral("Palettes");
      row.icon = paletteIcon(palette.colors, QSize(16, 16));
      items.push_back(
          {row, [this, shown = *field, id = palette.id]() { chooseCategoryPalette(shown, id); }});
    }
  } else if (field) {
    const ColormapChoice& choice = renderer_.fields()[*field].analysis.colormap;
    for (const Colormap& map : colormaps()) {
      SearchItem row;
      row.text = overlay::fromView(map.label);
      row.detail = colormapGroupName(map.group);
      row.current = &map == choice.map;
      row.group = QStringLiteral("Colormaps");
      row.icon = colormapIcon(map, choice.reversed, QSize(16, 16));
      items.push_back(
          {row, [this, shown = *field, id = std::string(map.id), reversed = choice.reversed]() {
             chooseColormap(shown, id, reversed);
           }});
    }
  }
  // Named window actions are commands. Shortcut-only actions have no text.
  const auto commands = actions();
  for (QAction* action : commands) {
    if (action->text().isEmpty())
      continue;
    items.push_back(actionItem(action, QStringLiteral("Commands")));
  }
  return items;
}

std::optional<size_t> ViewerWindow::colorField() const {
  const Pane& pane = renderer_.panes()[activePane_];
  if (pane.shown.size() != 1) {
    return std::nullopt;
  }
  return pane.shown.front();
}

void ViewerWindow::chooseColormap(size_t field, const std::string& id, bool reversed) {
  if (renderer_.setColormap(field, id, reversed)) {
    fieldChanged(field);
  }
}

void ViewerWindow::clipField(size_t field, double lo, double hi) {
  renderer_.setClipRange(field, lo, hi);
  showClipRange(field);
}

void ViewerWindow::chooseCategoryPalette(size_t field, const QString& id) {
  if (renderer_.setCategoryPalette(field, id.toStdString())) {
    fieldChanged(field);
  }
}

void ViewerWindow::changeCategoryColor(size_t field,
                                       int entry,
                                       const std::optional<QColor>& color) {
  const auto value = categoryValue(renderer_.fields()[field].analysis, entry);
  if (value && renderer_.setCategoryColor(field, *value, lutRgb(color))) {
    fieldChanged(field);
  }
}

void ViewerWindow::showClipRange(size_t field) {
  const double* clip = renderer_.fields()[field].clipRange;
  for (size_t tile = 0; tile < legends_.size(); ++tile) {
    if (renderer_.tiles()[tile].field == field) {
      legends_[tile]->setClipRange(clip[0], clip[1]);
    }
  }
  if (colorField() == field) {
    colorPanel_->setClipRange(clip[0], clip[1]);
  }
}

void ViewerWindow::syncColorPanel() {
  const std::optional<size_t> field = colorField();
  if (!field) {
    const Pane& pane = renderer_.panes()[activePane_];
    QString unavailable = QStringLiteral("Color: no field shown");
    if (pane.shown.size() > 1) {
      unavailable = QStringLiteral("Color: click a legend gradient or category swatch");
    }
    colorAction_->setEnabled(false);
    colorAction_->setToolTip(unavailable);
    colorAction_->setChecked(false);
    return;
  }
  const SceneField& scene = renderer_.fields()[*field];
  colorAction_->setEnabled(true);
  colorAction_->setToolTip(railToolTip(colorAction_));
  colorPanel_->setField(overlay::fromView(scene.field.name));
  if (scene.analysis.categorical) {
    colorPanel_->setCategories(paletteOptions(scene.analysis),
                               paletteId(scene.analysis.coloring),
                               categoricalEntries(scene.lut, scene.analysis));
  } else {
    colorPanel_->setColormap(scene.analysis.colormap);
  }
  if (colorPanel_->isVisible()) {
    updateColorRange();
    layoutOverlays(); // the panel's sections follow the field's kind
  }
}

void ViewerWindow::updateColorRange() {
  const std::optional<size_t> field = colorField();
  if (!field || renderer_.fields()[*field].analysis.categorical) {
    return;
  }
  const double* range = renderer_.fields()[*field].globalRange;
  colorPanel_->setRange(range[0], range[1], renderer_.fieldHistogram(*field, kHistogramBins));
  showClipRange(*field);
}

void ViewerWindow::setSurfaceLook(const SurfaceLook& look) {
  if (!seeThrough(look.style)) {
    styleBeforeSeeThrough_ = look.style;
  }
  renderer_.setSurfaceLook(look);
  stylePanel_->setLook(renderer_.getSurfaceLook());
  layoutOverlays(); // the panel shows the Opacity row for X-ray, Density for Glass
}

void ViewerWindow::syncVectors() {
  activeVectorIdx_ = -1;
  vectorsAction_->setChecked(false);
  vectorsAction_->setEnabled(!vectorFields_.empty());
  vectorsAction_->setToolTip(vectorFields_.empty()
                                 ? QStringLiteral("Vector glyphs: no 3-component arrays")
                                 : railToolTip(vectorsAction_));
}

// 'v': cycle vector-field glyphs (each 3-component array, then off).
void ViewerWindow::cycleVectorField() {
  if (vectorFields_.empty()) {
    notice_->post(QStringLiteral("No vector field in this mesh"), NoticeKind::Error);
    return;
  }
  activeVectorIdx_ = (activeVectorIdx_ + 1) % (static_cast<int>(vectorFields_.size()) + 1);
  if (activeVectorIdx_ == static_cast<int>(vectorFields_.size())) {
    activeVectorIdx_ = -1;
    renderer_.setVectorGlyphs("", FieldAssociation::Point);
    notice_->post(QStringLiteral("Vector glyphs off"), NoticeKind::Info);
  } else {
    const ScalarField& field = vectorFields_[static_cast<size_t>(activeVectorIdx_)];
    if (renderer_.setVectorGlyphs(field.name, field.association)) {
      notice_->post(QStringLiteral("Vector glyphs: ") + scalarTitle(field), NoticeKind::Info);
    }
  }
  if (vectorsAction_) {
    vectorsAction_->setChecked(activeVectorIdx_ >= 0);
  }
}

void ViewerWindow::buildRail() {
  rail_ = new ToolRail(vtkWidget_);
  const auto addTool = [this](Lucide icon, const QString& name, const QKeySequence& key) {
    auto* action = new QAction(lucideIcon(icon, kRailIconSize), name, this);
    action->setShortcut(key);
    action->setToolTip(railToolTip(action));
    rail_->addTool(action);
    addAction(action);
    return action;
  };

  layersAction_ = addTool(Lucide::Layers, QStringLiteral("Layers"), QKeySequence());
  layersAction_->setCheckable(true);
  QObject::connect(layersAction_, &QAction::toggled, this, [this](bool open) {
    layersPanel_->setVisible(open);
    layoutOverlays();
  });

  colorAction_ = addTool(Lucide::Palette, QStringLiteral("Color"), QKeySequence());
  colorAction_->setCheckable(true);
  QObject::connect(colorAction_, &QAction::toggled, this, [this](bool open) {
    // The histogram is only computed while someone can see it.
    if (open) {
      updateColorRange();
    }
    colorPanel_->setVisible(open);
    layoutOverlays();
  });
  // One panel beside the rail at a time.
  panels_ = new QActionGroup(this);
  panels_->setExclusionPolicy(QActionGroup::ExclusionPolicy::ExclusiveOptional);
  panels_->addAction(layersAction_);
  panels_->addAction(colorAction_);

  styleAction_ = addTool(Lucide::Box, QStringLiteral("Style"), QKeySequence());
  styleAction_->setCheckable(true);
  panels_->addAction(styleAction_);
  QObject::connect(styleAction_, &QAction::toggled, this, [this](bool open) {
    stylePanel_->setVisible(open);
    layoutOverlays();
  });
  // S and W replace VTK's own surface and wireframe keys, which vv's camera style drops.
  // X and G toggle their style from anywhere, back to the last opaque one, which for
  // S and W is the style they set.
  const auto addStyle = [this](Lucide icon, const char* name, Qt::Key key, SurfaceStyle style) {
    auto* action = new QAction(lucideIcon(icon, kRailIconSize), QString::fromUtf8(name), this);
    action->setShortcut(QKeySequence(key));
    addAction(action);
    QObject::connect(action, &QAction::triggered, this, [this, style]() {
      SurfaceLook look = renderer_.getSurfaceLook();
      look.style = look.style == style ? styleBeforeSeeThrough_ : style;
      setSurfaceLook(look);
    });
  };
  addStyle(Lucide::Box, "Solid", Qt::Key_S, SurfaceStyle::Solid);
  addStyle(Lucide::Globe, "Wireframe", Qt::Key_W, SurfaceStyle::Wireframe);
  addStyle(Lucide::ScanEye, "X-ray", Qt::Key_X, SurfaceStyle::XRay);
  addStyle(Lucide::Gem, "Glass", Qt::Key_G, SurfaceStyle::Glass);

  // A mode beside the panels, not one of them: it stays on while a panel opens.
  probeAction_ = addTool(Lucide::Crosshair, QStringLiteral("Probe"), QKeySequence(Qt::Key_P));
  probeAction_->setCheckable(true);
  QObject::connect(probeAction_, &QAction::toggled, this, [this](bool on) {
    if (!painting()) {
      vtkWidget_->setCursor(sceneCursor());
    }
    if (!on) {
      unpin();
      hideProbe();
      return;
    }
    // Read what is already under the pointer, e.g. after pressing P over a mesh.
    const QPoint pos = vtkWidget_->mapFromGlobal(QCursor::pos());
    if (!painting() && vtkWidget_->rect().contains(pos) && !vtkWidget_->childAt(pos)) {
      requestProbe(pos);
    }
  });

  brushAction_ = addTool(Lucide::Brush, QStringLiteral("Annotate"), QKeySequence(Qt::Key_B));
  brushAction_->setCheckable(true);
  syncPaintable();
  connect(brushAction_, &QAction::triggered, this, &ViewerWindow::toggleBrush);
  const auto shortcut = [this](const QKeySequence& key, auto handler) {
    auto* action = new QAction(this);
    action->setShortcut(key);
    addAction(action);
    QObject::connect(action, &QAction::triggered, this, handler);
    return action;
  };
  // '=' and '_' so the brush keys need no Shift.
  for (const auto key : {Qt::Key_Plus, Qt::Key_Equal, Qt::Key_Minus, Qt::Key_Underscore}) {
    const int step = key == Qt::Key_Plus || key == Qt::Key_Equal ? 1 : -1;
    brushKeys_.push_back(
        shortcut(QKeySequence(key), [this, step]() { setBrushRings(brushRings_ + step); }));
  }
  brushKeys_.push_back(shortcut(QKeySequence(Qt::Key_F2), [this]() {
    if (strokeValue_)
      return;
    if (ColorBarWidget* legend = annotationLegend()) {
      legend->editLabel(
          labelEntry(renderer_.fields()[selection_->field].analysis, selection_->value), false);
    }
  }));
  for (const int step : {-1, 1}) {
    brushKeys_.push_back(
        shortcut(QKeySequence(Qt::ALT | (step < 0 ? Qt::Key_Up : Qt::Key_Down)), [this, step]() {
          if (annotating()) {
            const int entry =
                labelEntry(renderer_.fields()[selection_->field].analysis, selection_->value);
            moveLabel(selection_->field, entry, entry + step);
          }
        }));
  }
  for (const auto key : {Qt::Key_Backspace, Qt::Key_Delete}) {
    brushKeys_.push_back(shortcut(QKeySequence(key), [this]() {
      if (annotating()) {
        removeLabel(selection_->field, selection_->value);
      }
    }));
  }
  // Spell out both shortcuts because QKeySequence::SaveAs is empty on Windows.
  constexpr int save = static_cast<int>(Qt::CTRL) | Qt::Key_S;
  save_ = shortcut(QKeySequence(save), [this]() { saveMesh(SaveMode::InPlace); });
  saveAs_ = shortcut(QKeySequence(save | static_cast<int>(Qt::SHIFT)),
                     [this]() { saveMesh(SaveMode::NewFile); });
  undoKey_ = shortcut(QKeySequence(QKeySequence::Undo), [this]() { undoLabels(); });
  undoKey_->setText("Undo");
  save_->setText("Save");
  saveAs_->setText("Save as…");
  syncEditActions();
  brushBar_ = new BrushBar(undoKey_, save_, saveAs_, vtkWidget_);
  brushBar_->setRings(brushRings_);
  brushBar_->hide();
  const QString undo = QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText);
  keyHints_ =
      new KeyHints({{{QStringLiteral("A"), QStringLiteral("J")}, QStringLiteral("hold to paint")},
                    {{QStringLiteral("E"), QStringLiteral("K")}, QStringLiteral("hold to erase")},
                    {{QStringLiteral("1–9")}, QStringLiteral("pick label")},
                    {{QStringLiteral("+"), QStringLiteral("−")}, QStringLiteral("brush")},
                    {{QStringLiteral("T")}, QStringLiteral("compare")},
                    {{undo}, QStringLiteral("undo")}},
                   vtkWidget_);
  keyHints_->hide();
  connect(brushBar_, &BrushBar::ringsChosen, this, &ViewerWindow::setBrushRings);
  connect(brushBar_, &BrushBar::toolChanged, this, &ViewerWindow::updateTool);
  connect(brushBar_, &BrushBar::digitPressed, this, [this](int digit) {
    if (auto* legend = annotationLegend())
      legend->chooseShortcut(digit);
  });
  connect(brushBar_, &BrushBar::compareRequested, this, [this]() { openFieldList(0); });
  connect(brushBar_, &BrushBar::leaveRequested, this, &ViewerWindow::toggleBrush);

  vectorsAction_ = addTool(Lucide::Wind, QStringLiteral("Vector glyphs"), QKeySequence(Qt::Key_V));
  vectorsAction_->setCheckable(true);
  syncVectors();
  // triggered, not toggled: a click steps to the next field, and cycleVectorField
  // sets the checked state to whether glyphs are showing.
  QObject::connect(vectorsAction_, &QAction::triggered, this, [this]() { cycleVectorField(); });

  rail_->addSeparator();
  QObject::connect(
      addTool(Lucide::RotateCcw, QStringLiteral("Reset view"), QKeySequence(Qt::Key_R)),
      &QAction::triggered,
      this,
      [this]() {
        renderer_.resetCamera();
        for (SliceView* view : sliceViews_) {
          view->resetCamera();
        }
        refreshProbe();
      });
  QObject::connect(addTool(Lucide::Camera, QStringLiteral("Save snapshot"), QKeySequence()),
                   &QAction::triggered,
                   this,
                   [this]() { saveSnapshot(); });

  // The active pane's field list, also on its pager.
  fieldsAction_ = new QAction(QStringLiteral("Choose fields…"), this);
  fieldsAction_->setShortcut(QKeySequence(Qt::Key_F));
  addAction(fieldsAction_);
  QObject::connect(
      fieldsAction_, &QAction::triggered, this, [this]() { openFieldList(activePane_); });
  explodeAction_ = new QAction(QStringLiteral("Exploded view"), this);
  explodeAction_->setShortcut(QKeySequence(Qt::Key_T));
  addAction(explodeAction_);
  QObject::connect(explodeAction_, &QAction::triggered, this, [this]() {
    if (annotating())
      cycleComparisons();
    else
      explode(activePane_);
  });
  if (paneUi_.size() > 1) {
    linkAction_ = new QAction(QStringLiteral("Link fields across files"), this);
    linkAction_->setCheckable(true);
    linkAction_->setChecked(renderer_.fieldsLinked());
    addAction(linkAction_);
    QObject::connect(linkAction_, &QAction::toggled, this, [this](bool linked) {
      renderer_.setFieldsLinked(linked);
    });
  }

  // Qt reads Ctrl as Cmd on macOS. A search field takes neither, so it opens the palette
  // while one has the focus, and closes it from its own.
  auto* palette = new QAction(this);
  palette->setShortcut(QKeySequence(static_cast<int>(Qt::CTRL) | Qt::Key_K));
  addAction(palette);
  QObject::connect(palette, &QAction::triggered, this, [this]() { togglePalette(); });

  // Esc dismisses the open panel before changing the active interaction.
  auto* escape = new QAction(this);
  escape->setShortcut(QKeySequence(Qt::Key_Escape));
  addAction(escape);
  QObject::connect(escape, &QAction::triggered, this, [this]() {
    if (QAction* open = panels_->checkedAction()) {
      open->setChecked(false);
    } else if (enlarged_) {
      enlargeSliceView(nullptr);
    } else if (pin_) {
      unpin();
    } else {
      endAnnotation();
    }
  });
  rail_->show();
}

// The 3-D view with the legends that explain its colors; the rail, panels and
// bars are left out.
void ViewerWindow::saveSnapshot() {
  QString suggested = QStringLiteral("vv.png");
  if (!load_.meshes.names.empty()) {
    const QFileInfo fi(overlay::fromView(load_.meshes.names.front()));
    suggested = fi.dir().filePath(fi.completeBaseName() + QStringLiteral(".png"));
  }
  const QString path = QFileDialog::getSaveFileName(
      this, QStringLiteral("Save snapshot"), suggested, QStringLiteral("PNG image (*.png)"));
  if (path.isEmpty()) {
    return;
  }

  std::vector<QWidget*> labels;
  for (const PaneUi& ui : paneUi_) {
    if (ui.label) {
      labels.push_back(ui.label);
    }
  }
  const QImage image = snapshotWithLegends(
      vtkWidget_->grabFramebuffer(), vtkWidget_->devicePixelRatioF(), legends_, labels);
  if (!image.save(path, "PNG")) {
    notice_->post(QStringLiteral("Could not write ") + QDir::toNativeSeparators(path),
                  NoticeKind::Error);
    return;
  }
  notice_->post(QStringLiteral("Saved ") + QDir::toNativeSeparators(path), NoticeKind::Info);
}

QCursor ViewerWindow::sceneCursor() const {
  return probeAction_ && probeAction_->isChecked() ? Qt::CrossCursor : Qt::ArrowCursor;
}

void ViewerWindow::requestProbe(const QPointF& pos) {
  probePos_ = pos;
  if (!probeTimer_->isActive()) {
    probeTimer_->start();
  }
}

void ViewerWindow::refreshProbe() {
  if (pin_ || std::any_of(probeCards_.begin(), probeCards_.end(), [](const auto* card) {
        return card->isVisible();
      })) {
    requestProbe(probePos_);
  }
}

void ViewerWindow::hideProbe() {
  probeTimer_->stop();
  for (ProbeCard* card : probeCards_) {
    card->hide();
  }
}

void ViewerWindow::showProbe() {
  // A pinned card waits under the palette and the field list, which hid it.
  if (palette_->isVisible() || menu_->isVisible()) {
    hideProbe();
    return;
  }
  std::optional<ProbeHit> hit;
  if (pin_) {
    hit = renderer_.probeAgain(*pin_);
  } else {
    const std::array<double, 2> display = displayPoint(vtkWidget_, probePos_);
    hit = renderer_.probe(display[0], display[1]);
  }
  if (!hit) {
    hideProbe();
    return;
  }
  const auto matches = renderer_.matchingProbes(*hit);
  while (probeCards_.size() < matches.size()) {
    auto* card = new ProbeCard(vtkWidget_);
    connect(card, &ProbeCard::unpinRequested, this, &ViewerWindow::unpin);
    probeCards_.push_back(card);
  }
  for (size_t i = 0; i < probeCards_.size(); ++i) {
    ProbeCard* card = probeCards_[i];
    if (i >= matches.size()) {
      card->hide();
      continue;
    }
    const auto& match = matches[i];
    const auto display = renderer_.displayPosition(match);
    if (!display) {
      card->hide();
      continue;
    }
    const QPoint point = widgetPoint(vtkWidget_, *display).toPoint();
    const QRect bounds = viewportRect(vtkWidget_, renderer_.tiles()[match.tile].viewport);
    if (!bounds.contains(point)) {
      card->hide();
      continue;
    }
    ProbeReading reading;
    reading.source = meshSource(match.mesh);
    reading.field = overlay::fromView(match.field);
    reading.value = match.value;
    if (match.category) {
      reading.category = {overlay::fromView(match.category->label),
                          overlay::toQColor(match.category->rgb)};
    }
    reading.cell = static_cast<qint64>(match.cell);
    card->setPinned(pin_.has_value());
    card->setReading(reading);
    card->moveNear(point, bounds);
    card->show();
  }
  stackOverlays();
}

void ViewerWindow::pinProbe(const QPointF& pos) {
  const std::array<double, 2> display = displayPoint(vtkWidget_, pos);
  const std::optional<ProbeHit> hit = renderer_.probe(display[0], display[1]);
  if (!hit) {
    unpin();
    return;
  }
  pin_ = hit;
  renderer_.setPinMarker(pin_);
  showProbe();
  restartTrace();
}

void ViewerWindow::unpin() {
  if (!pin_) {
    return;
  }
  pin_.reset();
  renderer_.setPinMarker(std::nullopt);
  hideProbe();
  restartTrace();
}

std::optional<size_t> ViewerWindow::tracedField() const {
  if (!playbackBar_ || !pin_ || pin_->mesh != load_.temporalMesh) {
    return std::nullopt;
  }
  const std::optional<ProbeHit> shown = renderer_.probeAgain(*pin_);
  const auto field = shown ? renderer_.tiles()[shown->tile].field : std::nullopt;
  return field && temporalFields_.count(*field) != 0 ? field : std::nullopt;
}

void ViewerWindow::restartTrace() {
  if (!playbackBar_) {
    return;
  }
  traced_ = tracedField();
  trace_.reset(traced_ ? temporal_->steps() : 0);
  if (traced_) {
    traceTimer_->start();
  } else {
    traceTimer_->stop();
  }
  showTrace();
}

void ViewerWindow::readTrace() {
  if (!pin_ || !traced_) {
    traceTimer_->stop();
    return;
  }
  const SceneField& field = renderer_.fields()[*traced_];
  readTraceFrames(
      *temporal_, traceFrame_, pin_->at, field.field, field.analysis, trace_, kTraceBudget);
  if (trace_.complete()) {
    traceTimer_->stop();
  }
  showTrace();
}

void ViewerWindow::showTrace() {
  if (!traced_ || !pin_ || trace_.frames() == 0) {
    playbackBar_->setTraceLabel(QStringLiteral("Pin a point with the probe to trace it"));
    playbackBar_->setTrace({}, 0.0, 1.0);
    return;
  }
  const SceneField& field = renderer_.fields()[*traced_];
  playbackBar_->setTraceLabel(
      QStringLiteral("%1 at cell %2").arg(overlay::fromView(field.field.name)).arg(pin_->cell));
  playbackBar_->setTrace(trace_.values(), field.globalRange[0], field.globalRange[1]);
}

// What tells the mesh apart from the others: its file, after the file's letter, among
// several files, its part among several parts of its file, or both.
QString ViewerWindow::meshSource(size_t mesh) const {
  const std::vector<MeshGroup>& groups = load_.meshes.groups;
  for (size_t index = 0; index < groups.size(); ++index) {
    const MeshGroup& group = groups[index];
    if (std::find(group.partIndices.begin(), group.partIndices.end(), mesh) ==
        group.partIndices.end()) {
      continue;
    }
    QStringList names;
    if (groups.size() > 1) {
      names << fileLetter(index) << overlay::fromView(group.name);
    }
    if (group.partIndices.size() > 1 && mesh < load_.meshes.partNames.size()) {
      names << overlay::fromView(load_.meshes.partNames[mesh]);
    }
    return names.join(QStringLiteral(" · "));
  }
  return {};
}

void ViewerWindow::onViewportResize() {
  // A resize can arrive while the window is still being built.
  if (!fieldsAction_) {
    return;
  }
  syncLayoutMetrics();
  panesChanged();
  // The widget drew before the new layout.
  vtkWidget_->renderWindow()->Render();
}

UpdateButton ViewerWindow::updateButton() {
  if (!updateButton_) {
    updateButton_ = new QToolButton(vtkWidget_);
    updateButton_->setFixedSize(36, 36);
    updateButton_->hide();
    stackOverlays();
  }
  return {*updateButton_, [this](const QString& text, bool error) {
            notice_->post(text, error ? NoticeKind::Error : NoticeKind::Info);
          }};
}

void ViewerWindow::syncMinimumSize() {
  QSize minimum(0, 0);
  if (playbackBar_) {
    // Narrower, the bar's controls would overlap; shorter, the bar would reach the
    // view's edge or the rail would come down over it.
    minimum = playbackBarViewMinimum(*playbackBar_, kOverlayMargin);
    minimum.rheight() += rail_->sizeHint().height() + kOverlayGap;
  }
  // Beside an enlarged slice, an open panel would not fit in the view's share of the window.
  for (const QWidget* panel :
       std::initializer_list<const QWidget*>{layersPanel_, colorPanel_, stylePanel_}) {
    if (enlarged_ && !panel->isHidden()) {
      minimum.setWidth(std::max(minimum.width(),
                                2 * kOverlayMargin + rail_->sizeHint().width() + kRailPanelGap +
                                    panel->sizeHint().width()));
    }
  }
  vtkWidget_->setMinimumSize(minimum);
}

void ViewerWindow::layoutOverlays() {
  // A panel's signal can ask before the panes exist.
  if (paneUi_.empty()) {
    return;
  }
  if (rail_) {
    syncMinimumSize();
  }
  if (playbackBar_) {
    playbackBar_->setGeometry(
        playbackBarGeometry(vtkWidget_->size(), *playbackBar_, kOverlayMargin));
  }
  if (rail_) {
    rail_->setGeometry(railGeometry(vtkWidget_, rail_, playbackBar_));
    const int width = vtkWidget_->width();
    const int left = rail_->geometry().right() + 1 + kRailPanelGap;
    if (annotating()) {
      const QSize size = brushBar_->fitWidth(width - left - kOverlayMargin);
      brushBar_->setGeometry(
          QRect(QPoint(std::max(left, (width - size.width()) / 2), kOverlayMargin), size));
      const QSize hints = keyHints_->sizeHint();
      keyHints_->setGeometry(QRect(QPoint((width - hints.width()) / 2,
                                          vtkWidget_->height() - hints.height() - kOverlayMargin),
                                   hints));
    }
    if (keyHints_)
      keyHints_->setVisible(annotating() && keyHints_->x() >= left &&
                            keyHints_->y() > brushBar_->geometry().bottom());
    if (notice_)
      notice_->setTop(annotating() ? brushBar_->geometry().bottom() + 1 + kOverlayGap
                                   : kOverlayMargin);
  }
  layoutPanes();
  palette_->setGeometry(vtkWidget_->rect());
  if (rail_) {
    std::vector<const QWidget*> barsBelow{playbackBar_, keyHints_};
    for (const PaneUi& ui : paneUi_) {
      if (ui.pager && ui.pager->parentWidget() == vtkWidget_) {
        barsBelow.push_back(ui.pager);
      }
    }
    const auto besideRail = [this, &barsBelow](int width) {
      return railPanelArea(vtkWidget_, rail_->geometry(), width, brushBar_, barsBelow);
    };
    if (!layersPanel_->isHidden()) {
      const QRect area = besideRail(layersPanel_->sizeHint().width());
      layersPanel_->setGeometry(
          railPanelGeometry(area, rail_->geometry(), layersPanel_->fittedSize(area.height())));
    }
    if (!colorPanel_->isHidden()) {
      const QRect area = besideRail(colorPanel_->sizeHint().width());
      colorPanel_->setGeometry(
          railPanelGeometry(area, rail_->geometry(), colorPanel_->fittedSize(area.height())));
    }
    if (!stylePanel_->isHidden()) {
      const QSize size = stylePanel_->sizeHint();
      stylePanel_->setGeometry(
          railPanelGeometry(besideRail(size.width()), rail_->geometry(), size));
    }
  }
  stackOverlays();
}

void ViewerWindow::layoutPanes() {
  const std::vector<Pane>& panes = renderer_.panes();
  for (size_t index = 0; index < panes.size(); ++index) {
    const Pane& pane = panes[index];
    const PaneUi& ui = paneUi_[index];
    const QRect area = viewportRect(vtkWidget_, pane.viewport);
    if (ui.label) {
      ui.label->setGeometry(area);
      ui.label->lower();
    }
    // Bottom center of its pane, unless the playback bar holds it.
    QRect pager;
    if (ui.pager && ui.pager->parentWidget() == vtkWidget_) {
      const int height = ui.pager->sizeHint().height();
      QRect strip = area.adjusted(kFacetLegendMargin, 0, -kFacetLegendMargin, 0);
      strip.setTop(area.bottom() + 1 - kOverlayMargin - height);
      strip.setHeight(height);
      if (rail_ && strip.intersects(rail_->geometry())) {
        strip.setLeft(rail_->geometry().right() + 1 + kOverlayGap);
      }
      const QSize size = ui.pager->fitWidth(std::max(0, strip.width()));
      const bool fits = size.width() <= strip.width() && area.contains(strip);
      if (fits) {
        pager = QRect(QPoint(strip.left() + (strip.width() - size.width()) / 2, strip.top()), size);
        ui.pager->setGeometry(pager);
      }
      ui.pager->setVisible(fits && !annotating());
    }
    if (annotating())
      pager = keyHints_->isHidden() ? QRect() : keyHints_->geometry();
    for (size_t tile = pane.firstTile; tile < pane.firstTile + pane.tileCount; ++tile) {
      if (!legends_[tile]->isHidden()) {
        const Tile& shown = renderer_.tiles()[tile];
        QRect bounds = viewportRect(vtkWidget_, shown.viewport);
        if (annotating() && bounds.intersects(brushBar_->geometry()))
          bounds.setTop(brushBar_->geometry().bottom() + 1);
        legends_[tile]->setGeometry(
            legendGeometry(bounds, legends_[tile], pane.shown.size() <= 1, pager));
      }
    }
  }
}

void ViewerWindow::stackOverlays() {
  if (updateButton_) {
    QRect corner = updateButton_->rect();
    corner.moveTopRight({vtkWidget_->width() - kOverlayMargin - 1, kOverlayMargin});
    for (const auto* legend : legends_) {
      if (!legend->isHidden() && corner.intersects(legend->geometry()))
        corner.moveRight(
            std::max(kOverlayMargin + corner.width() - 1, legend->x() - kOverlayGap - 1));
    }
    if (annotating() && corner.intersects(brushBar_->geometry()))
      corner.moveTop(brushBar_->geometry().bottom() + 1 + kOverlayGap);
    updateButton_->move(corner.topLeft());
  }
  for (ColorBarWidget* legend : legends_) {
    legend->raise();
  }
  for (ProbeCard* card : probeCards_) {
    card->raise();
  }
  for (const PaneUi& ui : paneUi_) {
    if (ui.pager && ui.pager->parentWidget() == vtkWidget_) {
      ui.pager->raise();
    }
  }
  overlay::stackOverlays({playbackBar_,
                          brushBar_,
                          keyHints_,
                          updateButton_,
                          notice_,
                          rail_,
                          layersPanel_,
                          colorPanel_,
                          stylePanel_,
                          menu_,
                          palette_});
}
