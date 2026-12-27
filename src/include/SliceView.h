#pragma once
#include "VolumeScene.h"

#include <QPoint>
#include <QVTKOpenGLNativeWidget.h>
#include <array>
#include <utility>
#include <vtkSmartPointer.h>

class QLabel;
class QSlider;
class QToolButton;
class vtkImageData;
class vtkImageSliceMapper;
class vtkPoints;
class vtkRenderer;

// One orthogonal slice of the scene's volume, in radiological convention: patient
// left on screen right. A click sets the crosshair and the wheel or slider steps the slice.
// Pinch or Ctrl+wheel zooms at the pointer, after which a left drag moves the image; before
// that, or with Shift, it drags the crosshair. Right drag sets window and level. On a trackpad
// a two-finger scroll also moves a zoomed image, and steps the slice with Shift or at fit.
class SliceView : public QVTKOpenGLNativeWidget {
  Q_OBJECT
public:
  SliceView(VolumeScene& scene, SliceOrientation orientation, QWidget* parent);

  // After the cursor, the gray window or the label display changed; renders.
  void refresh();
  void resetCamera();              // renders
  void setEnlarged(bool enlarged); // what the enlarge button offers

signals:
  // This view moved the cursor or changed the gray window, which every view shows.
  void sceneChanged();
  void enlargeToggled();

protected:
  bool event(QEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

private:
  void updateSlice(); // without rendering
  void stepSlice(int steps);
  void moveCursorTo(const QPoint& pos);
  double worldPerPixel() const;
  void zoomAt(const QPointF& pos, double factor);
  void panBy(const QPoint& pixels);
  void revealCursor(); // after the crosshair moved in the slice; without rendering
  bool pannable() const {
    return zoom_ > 1.0;
  }
  void fitCamera(); // to the zoom and pan, which it keeps on the slice; without rendering
  void updateCrosshair();

  VolumeScene& scene_;
  SliceOrientation orientation_;
  int axis_; // the voxel axis this view slices across
  // The camera's unit axes in world coordinates: into the screen, up it and across it.
  std::array<double, 3> direction_{};
  std::array<double, 3> up_{};
  std::array<double, 3> right_{};
  // A side of the slice: one voxel along it, across and up the screen, and its length in voxels.
  struct Side {
    std::array<double, 2> step;
    double voxels;
  };
  std::array<Side, 2> sides_{};
  vtkSmartPointer<vtkRenderer> renderer_;
  vtkSmartPointer<vtkImageSliceMapper> grayMapper_;
  vtkSmartPointer<vtkImageSliceMapper> labelMapper_;
  vtkSmartPointer<vtkImageData> labelSlice_;
  std::pair<int, vtkMTimeType> labelSliceKey_{}; // the slice index and label table it is for
  vtkSmartPointer<vtkImageSlice> labels_;
  vtkSmartPointer<vtkPoints> crosshairPoints_;
  QLabel* badge_ = nullptr;
  QSlider* slider_ = nullptr;
  QToolButton* fit_ = nullptr; // the zoom, while there is one to reset
  QToolButton* enlarge_ = nullptr;
  double zoom_ = 1.0;
  std::array<double, 2> pan_{};   // world offset from the volume's centre, across and up the screen
  std::array<int, 3> revealed_{}; // the crosshair within the slice that revealCursor last saw
  double wheelRemainder_ = 0.0;
  enum class Scroll { Slices, Pan, Zoom };
  Scroll scroll_ = Scroll::Slices; // what the scroll under way does
  Qt::MouseButton dragButton_ = Qt::NoButton;
  QPoint dragFrom_;       // the last pointer position while dragButton_ is held
  bool panning_ = false;  // whether that drag moves the image
  bool clicking_ = false; // a left press that may still end as a click
};
