#include "SliceView.h"

#include "LucideIcon.h"
#include "OverlayStyle.h"

#include <QApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyleOptionSlider>
#include <QToolButton>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <vtkActor.h>
#include <vtkCamera.h>
#include <vtkCellArray.h>
#include <vtkGenericOpenGLRenderWindow.h>
#include <vtkImageData.h>
#include <vtkImageProperty.h>
#include <vtkImageSlice.h>
#include <vtkImageSliceMapper.h>
#include <vtkImageStack.h>
#include <vtkLookupTable.h>
#include <vtkMath.h>
#include <vtkMatrix4x4.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkRenderer.h>

namespace {

constexpr int kBadgeMargin = 8;
constexpr int kControlSize = 24;
constexpr int kHandleSize = 12;
constexpr double kMaxZoom = 64.0;
constexpr double kKeyZoom = 1.25;
constexpr double kTapZoom = 3.0;
// Pixels of right drag that change window or level by the initial window.
constexpr double kWindowDragPixels = 300.0;

// Radiological convention in RAS world coordinates, indexed by SliceOrientation. The
// camera looks along direction: axial from the feet and coronal from the front, both
// with patient left on screen right; sagittal from the patient's left, with anterior
// on screen left.
struct ViewConvention {
  const char* name;
  std::array<double, 3> direction;
  std::array<double, 3> up;
};
constexpr std::array<ViewConvention, 3> kConventions{{
    {"Sagittal", {1.0, 0.0, 0.0}, {0.0, 0.0, 1.0}},
    {"Coronal", {0.0, -1.0, 0.0}, {0.0, 0.0, 1.0}},
    {"Axial", {0.0, 0.0, 1.0}, {0.0, 1.0, 0.0}},
}};

// A press on the track takes the handle there, and the wheel is left to the view.
class SliceSlider : public QSlider {
public:
  using QSlider::QSlider;

protected:
  void mousePressEvent(QMouseEvent* event) override {
    QStyleOptionSlider option;
    initStyleOption(&option);
    if (event->button() == Qt::LeftButton &&
        style()->hitTestComplexControl(QStyle::CC_Slider, &option, event->pos(), this) !=
            QStyle::SC_SliderHandle) {
      setValue(QStyle::sliderValueFromPosition(
          minimum(), maximum(), event->pos().y() - kHandleSize / 2, height() - kHandleSize, true));
      // The slice's place on the track can be away from the pointer, and only a press on the
      // handle starts a drag.
      initStyleOption(&option);
      const QPoint handle =
          style()
              ->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this)
              .center();
      QMouseEvent grab(event->type(),
                       handle,
                       mapToGlobal(handle),
                       event->button(),
                       event->buttons(),
                       event->modifiers());
      QSlider::mousePressEvent(&grab);
      return;
    }
    QSlider::mousePressEvent(event);
  }
  void wheelEvent(QWheelEvent* event) override {
    event->ignore();
  }
};

} // namespace

SliceView::SliceView(VolumeScene& scene, SliceOrientation orientation, QWidget* parent)
    : QVTKOpenGLNativeWidget(parent), scene_(scene), orientation_(orientation),
      axis_(scene.voxelAxis(orientation)), renderer_(vtkSmartPointer<vtkRenderer>::New()),
      grayMapper_(vtkSmartPointer<vtkImageSliceMapper>::New()),
      labelMapper_(vtkSmartPointer<vtkImageSliceMapper>::New()),
      labelSlice_(vtkSmartPointer<vtkImageData>::New()),
      labels_(vtkSmartPointer<vtkImageSlice>::New()),
      crosshairPoints_(vtkSmartPointer<vtkPoints>::New()) {
  setFocusPolicy(Qt::StrongFocus);
  setAttribute(Qt::WA_AcceptTouchEvents, false);
  vtkNew<vtkGenericOpenGLRenderWindow> window;
  window->SetMultiSamples(0);
  setRenderWindow(window);
  window->AddRenderer(renderer_);
  // The view handles its own input; VTK's default style would also turn the camera.
  interactor()->SetInteractorStyle(nullptr);
  ungrabGesture(Qt::PinchGesture); // VTK's grab keeps the native gestures from event()
  renderer_->SetBackground(0.0, 0.0, 0.0);

  // The slice plane's world normal, signed to follow the convention, and the
  // convention's up made perpendicular to it.
  const ViewConvention& view = kConventions[static_cast<size_t>(orientation)];
  for (int row = 0; row < 3; ++row) {
    direction_[static_cast<size_t>(row)] = scene.toWorld()->GetElement(row, axis_);
  }
  vtkMath::Normalize(direction_.data());
  if (vtkMath::Dot(direction_.data(), view.direction.data()) < 0.0) {
    vtkMath::MultiplyScalar(direction_.data(), -1.0);
  }
  up_ = view.up;
  const double along = vtkMath::Dot(up_.data(), direction_.data());
  for (size_t i = 0; i < 3; ++i) {
    up_[i] -= along * direction_[i];
  }
  vtkMath::Normalize(up_.data());
  vtkMath::Cross(direction_.data(), up_.data(), right_.data());
  for (int axis = 0, side = 0; axis < 3; ++axis) {
    if (axis == axis_) {
      continue;
    }
    std::array<double, 3> step{};
    for (int row = 0; row < 3; ++row) {
      step[static_cast<size_t>(row)] = scene.toWorld()->GetElement(row, axis);
    }
    vtkMath::MultiplyScalar(step.data(), scene.spacing()[static_cast<size_t>(axis)]);
    sides_[static_cast<size_t>(side++)] = {
        {vtkMath::Dot(step.data(), right_.data()), vtkMath::Dot(step.data(), up_.data())},
        scene.dimensions()[static_cast<size_t>(axis)] - 1.0};
  }

  // Edge-on, a single plane has no area between voxel centres. Show the full voxel instead.
  if (sides_[0].voxels == 0.0 || sides_[1].voxels == 0.0) {
    grayMapper_->BorderOn();
    labelMapper_->BorderOn();
  }
  vtkNew<vtkImageStack> stack;
  if (vtkImageData* intensity = scene.intensity()) {
    grayMapper_->SetInputData(intensity);
    grayMapper_->SetOrientation(axis_);
    vtkNew<vtkImageSlice> gray;
    gray->SetMapper(grayMapper_);
    gray->SetProperty(scene.grayProperty());
    gray->SetUserMatrix(scene.toWorld());
    stack->AddImage(gray);
  }
  labelMapper_->SetInputData(labelSlice_);
  labelMapper_->SetOrientation(axis_);
  vtkNew<vtkImageProperty> labelProperty;
  labelProperty->SetLookupTable(scene.labelTable());
  labelProperty->UseLookupTableScalarRangeOn();
  labelProperty->SetInterpolationTypeToNearest();
  labelProperty->SetLayerNumber(1);
  labels_->SetMapper(labelMapper_);
  labels_->SetProperty(labelProperty);
  labels_->SetUserMatrix(scene.toWorld());
  stack->AddImage(labels_);
  renderer_->AddViewProp(stack);

  vtkNew<vtkPolyData> lines;
  crosshairPoints_->SetNumberOfPoints(4);
  lines->SetPoints(crosshairPoints_);
  vtkNew<vtkCellArray> cells;
  const vtkIdType first[2] = {0, 1};
  const vtkIdType second[2] = {2, 3};
  cells->InsertNextCell(2, first);
  cells->InsertNextCell(2, second);
  lines->SetLines(cells);
  vtkNew<vtkPolyDataMapper> lineMapper;
  lineMapper->SetInputData(lines);
  vtkNew<vtkActor> crosshair;
  crosshair->SetMapper(lineMapper);
  const QColor accent = overlay::kAccentBright;
  crosshair->GetProperty()->SetColor(static_cast<double>(accent.redF()),
                                     static_cast<double>(accent.greenF()),
                                     static_cast<double>(accent.blueF()));
  crosshair->GetProperty()->SetOpacity(0.7);
  crosshair->GetProperty()->LightingOff();
  renderer_->AddActor(crosshair);

  renderer_->GetActiveCamera()->ParallelProjectionOn();

  badge_ = overlay::badge(this);
  // The overlay surface rather than the badge's faint fill, which bright slices wash out.
  badge_->setStyleSheet(QStringLiteral("QLabel { color: %1; background: %2; font-size: 11px;"
                                       "  border-radius: 6px; padding: 3px 7px; }")
                            .arg(overlay::css(overlay::kText), overlay::css(overlay::kSurface)));
  badge_->setAttribute(Qt::WA_TransparentForMouseEvents);
  badge_->move(kBadgeMargin, kBadgeMargin);

  const auto addButton = [this]() {
    auto* button = new QToolButton(this);
    button->setFocusPolicy(Qt::NoFocus);
    button->setCursor(Qt::ArrowCursor);
    button->setFixedHeight(kControlSize);
    button->setStyleSheet(QStringLiteral("QToolButton { color: %1; background: %2; border: none;"
                                         "  font-size: 11px; border-radius: 6px; padding: 0 6px; }"
                                         "QToolButton:hover { background: %3; }")
                              .arg(overlay::css(overlay::kText),
                                   overlay::css(overlay::kSurface),
                                   overlay::css(overlay::kIconDisabled)));
    return button;
  };
  fit_ = addButton();
  fit_->setToolTip(QStringLiteral("Fit the slice to the view (0)"));
  connect(fit_, &QToolButton::clicked, this, &SliceView::resetCamera);
  enlarge_ = addButton();
  enlarge_->setFixedWidth(kControlSize);
  enlarge_->setIconSize({14, 14});
  connect(enlarge_, &QToolButton::clicked, this, &SliceView::enlargeToggled);
  setEnlarged(false);

  const int last = scene.dimensions()[static_cast<size_t>(axis_)] - 1;
  slider_ = new SliceSlider(Qt::Vertical, this);
  slider_->setRange(0, last);
  slider_->setVisible(last > 0);
  slider_->setFocusPolicy(Qt::NoFocus);
  slider_->setCursor(Qt::ArrowCursor);
  slider_->setAccessibleName(QLatin1String(view.name) + QStringLiteral(" slice"));
  slider_->setStyleSheet(
      QStringLiteral("QSlider { background: transparent; }"
                     "QSlider::groove:vertical { width: 4px; background: %1; border-radius: 2px; }"
                     "QSlider::handle:vertical { height: %2px; margin: 0 -4px; border-radius: 6px;"
                     "  background: %3; }")
          .arg(overlay::css(overlay::kSurface),
               QString::number(kHandleSize),
               overlay::css(overlay::kAccent)));
  connect(slider_, &QSlider::valueChanged, this, [this](int index) {
    stepSlice(index - scene_.cursor()[static_cast<size_t>(axis_)]);
  });

  updateSlice();
  fitCamera();
  revealCursor();
}

void SliceView::refresh() {
  updateSlice();
  revealCursor();
  renderWindow()->Render();
}

void SliceView::updateSlice() {
  const int index = scene_.cursor()[static_cast<size_t>(axis_)];
  grayMapper_->SetSliceNumber(index);
  labels_->SetVisibility(scene_.hasLabels());
  if (scene_.hasLabels()) {
    const std::pair key{index, scene_.labelTable()->GetMTime()};
    if (labelSliceKey_ != key) {
      scene_.labelSlice(axis_, index, labelSlice_);
      labelSliceKey_ = key;
    }
    labelMapper_->SetSliceNumber(index);
  }
  updateCrosshair();
  badge_->setText(QStringLiteral("%1  %2 / %3")
                      .arg(QLatin1String(kConventions[static_cast<size_t>(orientation_)].name))
                      .arg(index + 1)
                      .arg(scene_.dimensions()[static_cast<size_t>(axis_)]));
  badge_->adjustSize();
  const QSignalBlocker blocked(slider_);
  slider_->setValue(index);
  renderer_->ResetCameraClippingRange();
}

void SliceView::resetCamera() {
  zoom_ = 1.0;
  pan_ = {};
  fitCamera();
  renderWindow()->Render();
}

void SliceView::fitCamera() {
  const auto bounds = scene_.worldBounds();
  const std::array<double, 3> centre{
      0.5 * (bounds[0] + bounds[1]), 0.5 * (bounds[2] + bounds[3]), 0.5 * (bounds[4] + bounds[5])};
  // Half the volume's extent across and up the screen.
  double halfWidth = 0.0;
  double halfHeight = 0.0;
  for (int corner = 0; corner < 8; ++corner) {
    const std::array<double, 3> offset{bounds[(corner & 1) ? 1 : 0] - centre[0],
                                       bounds[(corner & 2) ? 3 : 2] - centre[1],
                                       bounds[(corner & 4) ? 5 : 4] - centre[2]};
    halfWidth = std::max(halfWidth, std::abs(vtkMath::Dot(offset.data(), right_.data())));
    halfHeight = std::max(halfHeight, std::abs(vtkMath::Dot(offset.data(), up_.data())));
  }
  if (labelMapper_->GetBorder()) {
    for (const Side& side : sides_) {
      halfWidth += 0.5 * std::abs(side.step[0]);
      halfHeight += 0.5 * std::abs(side.step[1]);
    }
  }
  const double aspect = height() > 0 ? static_cast<double>(std::max(1, width())) / height() : 1.0;
  const double diagonal = std::sqrt(vtkMath::Distance2BetweenPoints(
      std::array<double, 3>{bounds[0], bounds[2], bounds[4]}.data(),
      std::array<double, 3>{bounds[1], bounds[3], bounds[5]}.data()));

  vtkCamera* camera = renderer_->GetActiveCamera();
  const double scale = 1.05 * std::max(halfHeight, halfWidth / aspect) / zoom_;
  // The furthest that zooming in at a point of the slice moves the centre, so that point stays
  // under the pointer; none at fit. Measured along the slice's sides, which can be tilted.
  const auto& [u, v] = sides_;
  const double limit = 0.5 * (1.0 - 1.0 / zoom_);
  const double area = u.step[0] * v.step[1] - u.step[1] * v.step[0];
  const double alongU = std::clamp(
      (pan_[0] * v.step[1] - pan_[1] * v.step[0]) / area, -limit * u.voxels, limit * u.voxels);
  const double alongV = std::clamp(
      (u.step[0] * pan_[1] - u.step[1] * pan_[0]) / area, -limit * v.voxels, limit * v.voxels);
  pan_ = {alongU * u.step[0] + alongV * v.step[0], alongU * u.step[1] + alongV * v.step[1]};

  std::array<double, 3> focal{};
  std::array<double, 3> position{};
  for (size_t i = 0; i < 3; ++i) {
    focal[i] = centre[i] + pan_[0] * right_[i] + pan_[1] * up_[i];
    position[i] = focal[i] - direction_[i] * (diagonal + 1.0);
  }
  camera->SetFocalPoint(focal.data());
  camera->SetPosition(position.data());
  camera->SetViewUp(up_.data());
  camera->SetParallelScale(scale);
  renderer_->ResetCameraClippingRange();

  fit_->setText(QStringLiteral("%1×").arg(zoom_, 0, 'f', 1));
  fit_->setVisible(zoom_ > 1.0);
  fit_->adjustSize();
  enlarge_->move(width() - kBadgeMargin - enlarge_->width(), kBadgeMargin);
  fit_->move(enlarge_->x() - 4 - fit_->width(), kBadgeMargin);
  const int top = enlarge_->geometry().bottom() + 1 + kBadgeMargin;
  slider_->setGeometry(enlarge_->x(), top, kControlSize, height() - kBadgeMargin - top);
  if (dragButton_ == Qt::NoButton) {
    setCursor(pannable() ? Qt::OpenHandCursor : Qt::CrossCursor);
  }
}

double SliceView::worldPerPixel() const {
  return 2.0 * renderer_->GetActiveCamera()->GetParallelScale() / std::max(1, height());
}

void SliceView::zoomAt(const QPointF& pos, double factor) {
  const double before = zoom_;
  zoom_ = std::clamp(zoom_ * factor, 1.0, kMaxZoom);
  // The point under the pointer stays there.
  const double shift = worldPerPixel() * (1.0 - before / zoom_);
  pan_[0] += (pos.x() - 0.5 * width()) * shift;
  pan_[1] += (0.5 * height() - pos.y()) * shift;
  fitCamera();
  renderWindow()->Render();
}

void SliceView::panBy(const QPoint& pixels) {
  pan_[0] -= pixels.x() * worldPerPixel();
  pan_[1] += pixels.y() * worldPerPixel();
  fitCamera();
  renderWindow()->Render();
}

void SliceView::revealCursor() {
  std::array<int, 3> cursor = scene_.cursor();
  cursor[static_cast<size_t>(axis_)] = 0;
  if (cursor == revealed_) {
    return; // only the slice changed, so a view moved off the crosshair stays there
  }
  revealed_ = cursor;
  // Dragged here, the crosshair may reach the edge; moved from elsewhere, it comes well inside.
  const double inside = dragButton_ == Qt::LeftButton ? 0.5 : 0.4;
  const std::array<double, 2> reach{inside * width() * worldPerPixel(),
                                    inside * height() * worldPerPixel()};
  const auto bounds = scene_.worldBounds();
  const auto at = scene_.voxelToWorld({static_cast<double>(scene_.cursor()[0]),
                                       static_cast<double>(scene_.cursor()[1]),
                                       static_cast<double>(scene_.cursor()[2])});
  std::array<double, 3> offset{};
  for (size_t i = 0; i < 3; ++i) {
    offset[i] = at[i] - 0.5 * (bounds[2 * i] + bounds[2 * i + 1]);
  }
  const std::array<double, 2> screen{vtkMath::Dot(offset.data(), right_.data()),
                                     vtkMath::Dot(offset.data(), up_.data())};
  for (size_t i = 0; i < 2; ++i) {
    pan_[i] = std::clamp(pan_[i], screen[i] - reach[i], screen[i] + reach[i]);
  }
  fitCamera();
  // Near the corner of a tilted slice, the limits can move the view off the crosshair again.
  // Where zooming in at it would lead, it always shows.
  if (std::abs(screen[0] - pan_[0]) > (0.5 * width() + 1.0) * worldPerPixel() ||
      std::abs(screen[1] - pan_[1]) > (0.5 * height() + 1.0) * worldPerPixel()) {
    pan_ = {screen[0] * (1.0 - 1.0 / zoom_), screen[1] * (1.0 - 1.0 / zoom_)};
    fitCamera();
  }
}

void SliceView::setEnlarged(bool enlarged) {
  enlarge_->setIcon(lucideIcon(enlarged ? Lucide::Minimize2 : Lucide::Maximize2, 14));
  enlarge_->setToolTip(enlarged ? QStringLiteral("Show every slice view (Esc)")
                                : QStringLiteral("Enlarge (double-click)"));
  enlarge_->setAccessibleName(enlarge_->toolTip());
}

void SliceView::updateCrosshair() {
  const auto& cursor = scene_.cursor();
  const auto& dims = scene_.dimensions();
  // Slightly in front of the slice so the lines never sink into the image.
  const double lift = 0.5 * *std::min_element(scene_.spacing().begin(), scene_.spacing().end());
  vtkIdType point = 0;
  for (int along = 0; along < 3; ++along) {
    if (along == axis_) {
      continue;
    }
    for (const int end : {0, dims[static_cast<size_t>(along)] - 1}) {
      std::array<double, 3> voxel{static_cast<double>(cursor[0]),
                                  static_cast<double>(cursor[1]),
                                  static_cast<double>(cursor[2])};
      voxel[static_cast<size_t>(along)] = end;
      std::array<double, 3> world = scene_.voxelToWorld(voxel);
      for (size_t i = 0; i < 3; ++i) {
        world[i] -= lift * direction_[i];
      }
      crosshairPoints_->SetPoint(point++, world.data());
    }
  }
  crosshairPoints_->Modified();
}

void SliceView::stepSlice(int steps) {
  std::array<int, 3> cursor = scene_.cursor();
  cursor[static_cast<size_t>(axis_)] += steps;
  if (scene_.setCursor(cursor)) {
    emit sceneChanged();
  }
}

void SliceView::moveCursorTo(const QPoint& pos) {
  const double ratio = devicePixelRatioF();
  // VTK counts pixel rows from the bottom one, row 0.
  renderer_->SetDisplayPoint(pos.x() * ratio, (height() - 1 - pos.y()) * ratio, 0.0);
  renderer_->DisplayToWorld();
  std::array<double, 4> world{};
  renderer_->GetWorldPoint(world.data());
  if (world[3] == 0.0) {
    return;
  }
  std::array<int, 3> voxel =
      scene_.worldToVoxel({world[0] / world[3], world[1] / world[3], world[2] / world[3]});
  // Parallel projection: whatever depth the point has, it stays on this view's slice.
  voxel[static_cast<size_t>(axis_)] = scene_.cursor()[static_cast<size_t>(axis_)];
  if (scene_.setCursor(voxel)) {
    emit sceneChanged();
  }
}

bool SliceView::event(QEvent* event) {
  if (event->type() == QEvent::NativeGesture) {
    const auto* gesture = static_cast<QNativeGestureEvent*>(event);
    const QPointF pos = gesturePos(this, gesture);
    if (gesture->gestureType() == Qt::ZoomNativeGesture) {
      scroll_ = Scroll::Pan; // fingers that slide while they pinch move the image
      zoomAt(pos, 1.0 + gesture->value());
    } else if (gesture->gestureType() == Qt::SmartZoomNativeGesture) {
      if (zoom_ > 1.0) {
        resetCamera();
      } else {
        zoomAt(pos, kTapZoom);
      }
    }
    return true;
  }
  return QVTKOpenGLNativeWidget::event(event);
}

void SliceView::mousePressEvent(QMouseEvent* event) {
  setFocus(Qt::MouseFocusReason);
  event->accept();
  if (dragButton_ != Qt::NoButton) {
    return;
  }
  dragButton_ = event->button();
  dragFrom_ = event->pos();
  const bool left = dragButton_ == Qt::LeftButton;
  panning_ = pannable() && (dragButton_ == Qt::MiddleButton ||
                            (left && !event->modifiers().testFlag(Qt::ShiftModifier)));
  clicking_ = left && panning_;
  if (panning_) {
    setCursor(Qt::ClosedHandCursor);
  } else if (left) {
    moveCursorTo(event->pos());
  }
}

void SliceView::mouseMoveEvent(QMouseEvent* event) {
  event->accept();
  const QPoint delta = event->pos() - dragFrom_;
  if (dragButton_ == Qt::NoButton ||
      (clicking_ && delta.manhattanLength() < QApplication::startDragDistance())) {
    return;
  }
  clicking_ = false;
  dragFrom_ = event->pos();
  if (panning_) {
    panBy(delta);
  } else if (dragButton_ == Qt::LeftButton) {
    moveCursorTo(event->pos());
  } else if (dragButton_ == Qt::RightButton) {
    scene_.adjustWindowLevel(delta.x() / kWindowDragPixels, delta.y() / kWindowDragPixels);
    emit sceneChanged();
  }
}

void SliceView::mouseReleaseEvent(QMouseEvent* event) {
  event->accept();
  if (event->button() != dragButton_) {
    return;
  }
  if (clicking_) {
    moveCursorTo(event->pos());
  }
  dragButton_ = Qt::NoButton;
  panning_ = clicking_ = false;
  setCursor(pannable() ? Qt::OpenHandCursor : Qt::CrossCursor);
}

void SliceView::mouseDoubleClickEvent(QMouseEvent* event) {
  event->accept();
  if (event->button() == Qt::LeftButton) {
    emit enlargeToggled();
  }
}

void SliceView::wheelEvent(QWheelEvent* event) {
  const QPoint delta = event->angleDelta();
  const double steps = (delta.y() != 0 ? delta.y() : delta.x()) / 120.0;
  // Only trackpads report phases. What a scroll does holds until the fingers lift and through
  // the momentum after, whatever a pinch or a released key changes meanwhile.
  if (event->phase() == Qt::NoScrollPhase) {
    scroll_ = Scroll::Slices;
  } else if (event->phase() == Qt::ScrollBegin) {
    const bool pans = pannable() && !event->modifiers().testFlag(Qt::ShiftModifier);
    scroll_ = pans ? Scroll::Pan : Scroll::Slices;
    wheelRemainder_ = 0.0;
  }
  if (event->modifiers().testFlag(Qt::ControlModifier)) {
    scroll_ = Scroll::Zoom;
  }
  if (scroll_ == Scroll::Zoom) {
    zoomAt(event->position(), std::pow(1.2, steps));
  } else if (scroll_ == Scroll::Pan) {
    panBy(event->pixelDelta());
  } else {
    // Trackpads send fractions of a notch; keep them until they add up to a slice.
    wheelRemainder_ += steps;
    const auto slices = static_cast<int>(wheelRemainder_);
    wheelRemainder_ -= slices;
    if (slices != 0) {
      stepSlice(slices);
    }
  }
  event->accept();
}

void SliceView::keyPressEvent(QKeyEvent* event) {
  switch (event->key()) {
  case Qt::Key_Up:
    stepSlice(1);
    break;
  case Qt::Key_Down:
    stepSlice(-1);
    break;
  case Qt::Key_PageUp:
    stepSlice(10);
    break;
  case Qt::Key_PageDown:
    stepSlice(-10);
    break;
  case Qt::Key_Plus:
  case Qt::Key_Equal:
    zoomAt(QPointF(0.5 * width(), 0.5 * height()), kKeyZoom);
    break;
  case Qt::Key_Minus:
    zoomAt(QPointF(0.5 * width(), 0.5 * height()), 1.0 / kKeyZoom);
    break;
  case Qt::Key_0:
    resetCamera();
    break;
  default:
    QVTKOpenGLNativeWidget::keyPressEvent(event);
    return;
  }
  event->accept();
}

void SliceView::resizeEvent(QResizeEvent* event) {
  QVTKOpenGLNativeWidget::resizeEvent(event);
  fitCamera();
}
