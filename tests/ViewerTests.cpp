#include "BrushBar.h"
#include "ColorBarWidget.h"
#include "ColorPanel.h"
#include "Extensions.h"
#include "LayersPanel.h"
#include "Menu.h"
#include "MenuTesting.h"
#include "Notice.h"
#include "OverlayStyle.h"
#include "PanelLabel.h"
#include "PlaybackBar.h"
#include "ProbeCard.h"
#include "Question.h"
#include "QuestionTesting.h"
#include "RegionBorders.h"
#include "ScalarPager.h"
#include "SliceView.h"
#include "StylePanel.h"
#include "TemporalSource.h"
#include "TestMeshes.h"
#include "ToolRail.h"
#include "ViewerWindow.h"
#include "VolumeScene.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPushButton>
#include <QResizeEvent>
#include <QSettings>
#include <QSlider>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QVTKOpenGLNativeWidget.h>
#include <QVariant>
#include <QWheelEvent>
#include <QtTest>
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QPointingDevice>
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <string_view>
#include <vtkActor.h>
#include <vtkActorCollection.h>
#include <vtkCamera.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkDataSetReader.h>
#include <vtkDataSetWriter.h>
#include <vtkFloatArray.h>
#include <vtkGenericOpenGLRenderWindow.h>
#include <vtkImageData.h>
#include <vtkIntArray.h>
#include <vtkLongLongArray.h>
#include <vtkLookupTable.h>
#include <vtkMapper.h>
#include <vtkMatrix4x4.h>
#include <vtkNIFTIImageWriter.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkRenderer.h>
#include <vtkRendererCollection.h>
#include <vtkStringArray.h>
#include <vtkXMLPolyDataReader.h>

#if __has_include(<vtkHDFWriter.h>)
#include <vtkHDFWriter.h>
#include <vtkInformation.h>
#include <vtkInformationVector.h>
#include <vtkPolyDataAlgorithm.h>
#include <vtkStreamingDemandDrivenPipeline.h>

class TemporalTestMesh : public vtkPolyDataAlgorithm {
public:
  static TemporalTestMesh* New();

protected:
  TemporalTestMesh() {
    SetNumberOfInputPorts(0);
  }

  int RequestInformation(vtkInformation*,
                         vtkInformationVector**,
                         vtkInformationVector* output) override {
    const double times[] = {0.0, 1.0};
    auto* info = output->GetInformationObject(0);
    info->Set(vtkStreamingDemandDrivenPipeline::TIME_STEPS(), times, 2);
    info->Set(vtkStreamingDemandDrivenPipeline::TIME_RANGE(), times, 2);
    return 1;
  }

  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector* output) override {
    auto* info = output->GetInformationObject(0);
    const double time = info->Get(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP());
    const auto fixture = testMeshes(1);
    auto* mesh = vtkPolyData::GetData(output);
    mesh->ShallowCopy(fixture.meshes.meshes.front());
    auto* values = mesh->GetPointData()->GetArray("voltage");
    for (vtkIdType i = 0; i < values->GetNumberOfTuples(); ++i) {
      values->SetTuple1(i, values->GetTuple1(i) + 100.0 * time);
    }
    return 1;
  }
};
vtkStandardNewMacro(TemporalTestMesh);
#endif

// Count submissions independently of GPU speed or the presence of a window server.
class CountingWindow : public vtkGenericOpenGLRenderWindow {
public:
  static CountingWindow* New();
  vtkTypeMacro(CountingWindow, vtkGenericOpenGLRenderWindow) void Render() override {
    ++renders;
  }
  int renders = 0;
};
vtkStandardNewMacro(CountingWindow);

class TestTemporalSource : public TemporalSource {
public:
  explicit TestTemporalSource(vtkDataSet* data) : source_(vtkSmartPointer<vtkPolyData>::New()) {
    source_->DeepCopy(data);
    timeValues_ = {0.0, 0.5, 1.0};
  }
  bool readStepInto(int step, vtkDataSet* target) override {
    if (!readable || !target || step < 0 || step >= steps()) {
      return false;
    }
    target->DeepCopy(source_);
    auto* values = target->GetPointData()->GetArray("voltage");
    for (vtkIdType i = 0; i < values->GetNumberOfTuples(); ++i) {
      values->SetComponent(i, 0, values->GetComponent(i, 0) + step);
    }
    for (int i = target->GetPointData()->GetNumberOfArrays(); i-- > 0;) {
      const char* name = target->GetPointData()->GetArrayName(i);
      if (std::find(active_.begin(), active_.end(), name) == active_.end()) {
        target->GetPointData()->RemoveArray(i);
      }
    }
    return true;
  }
  bool sampledScalarRange(const ScalarField& field, double out[2], int) override {
    auto* values = source_->GetPointData()->GetArray(field.name.c_str());
    if (!values || std::find(active_.begin(), active_.end(), field.name) == active_.end()) {
      return false;
    }
    values->GetRange(out);
    if (field.name == "voltage") {
      out[1] += steps() - 1;
    }
    return true;
  }
  void setActiveArrays(const std::vector<std::string>& names) override {
    active_ = names;
  }

  bool readable = true;

private:
  vtkSmartPointer<vtkPolyData> source_;
  std::vector<std::string> active_;
};

// QTest::mouseMove on a widget only moves the cursor on Qt 5.
void sendDrag(QWidget& widget,
              Qt::MouseButton button,
              const QPoint& from,
              const QPoint& to,
              Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  QTest::mousePress(&widget, button, modifiers, from);
  QMouseEvent move(QEvent::MouseMove, to, widget.mapToGlobal(to), Qt::NoButton, button, modifiers);
  QApplication::sendEvent(&widget, &move);
  QTest::mouseRelease(&widget, button, modifiers, to);
}

// A trackpad gesture as Qt delivers it: the local position is relative to the window.
void sendGesture(QWidget& widget, Qt::NativeGestureType type, double value, const QPoint& at) {
  const QPointF pos = widget.mapTo(widget.window(), at);
  const QPointF global = widget.mapToGlobal(at);
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
  QNativeGestureEvent gesture(
      type, QPointingDevice::primaryPointingDevice(), 2, pos, pos, global, value, {});
#else
  QNativeGestureEvent gesture(type, nullptr, pos, pos, global, value, 0, 0);
#endif
  QApplication::sendEvent(&widget, &gesture);
}

void sendGesture(QWidget& widget, Qt::NativeGestureType type, double value) {
  sendGesture(widget, type, value, widget.rect().center());
}

class ViewerTests : public QObject {
  Q_OBJECT

  static vtkIdType countValue(vtkDataArray* array, double value) {
    vtkIdType count = 0;
    for (vtkIdType tuple = 0; tuple < array->GetNumberOfTuples(); ++tuple) {
      count += array->GetTuple1(tuple) == value ? 1 : 0;
    }
    return count;
  }

  static std::unique_ptr<ViewerWindow>
  viewer(CountingWindow* window, MeshLoadResult load, const ViewerOptions& options) {
    auto result =
        std::unique_ptr<ViewerWindow>(new ViewerWindow(std::move(load), options, window, nullptr));
    result->vtkWidget_->resize(1200, 800);
    window->SetSize(1200, 800);
    result->onViewportResize();
    result->renderer_.resetCamera();
    return result;
  }

  static std::unique_ptr<ViewerWindow>
  explodedViewer(CountingWindow* window, int files, size_t fields) {
    auto load = testMeshes(files);
    auto* points = load.meshes.meshes.front()->GetPointData();
    points->RemoveArray("regions");
    for (size_t i = 1; i < fields; ++i) {
      vtkNew<vtkFloatArray> field;
      field->DeepCopy(points->GetArray("voltage"));
      field->SetName(("field" + std::to_string(i)).c_str());
      points->AddArray(field);
    }
    ViewerOptions options;
    options.explode = true;
    return viewer(window, std::move(load), options);
  }

  // The legends of the tiles showing the field of this name, in tile order.
  static std::vector<ColorBarWidget*> legendsOf(const ViewerWindow& view, const std::string& name) {
    std::vector<ColorBarWidget*> legends;
    const auto& tiles = view.renderer_.tiles();
    for (size_t tile = 0; tile < tiles.size(); ++tile) {
      if (tiles[tile].field && view.renderer_.fields()[*tiles[tile].field].field.name == name) {
        legends.push_back(view.legends_[tile]);
      }
    }
    return legends;
  }

  static ColorBarWidget* singleLegend(const ViewerWindow& view, const std::string& name) {
    const auto legends = legendsOf(view, name);
    return legends.size() == 1 ? legends.front() : nullptr;
  }

  // The pane's field at position alone, or plain geometry for -1.
  static void showAt(ViewerWindow& view, size_t pane, int position) {
    const std::vector<size_t>& fields = view.renderer_.panes()[pane].fields;
    view.showFields(pane,
                    position < 0 ? std::vector<size_t>{}
                                 : std::vector<size_t>{fields[static_cast<size_t>(position)]});
  }

  // A tile for every field of every pane.
  static void showEveryField(ViewerWindow& view) {
    for (size_t pane = 0; pane < view.renderer_.panes().size(); ++pane) {
      view.showFields(pane, view.renderer_.panes()[pane].fields);
    }
  }

  // Only the named field, in the first pane.
  static void showOnly(ViewerWindow& view, const std::string& name) {
    view.showFields(0, {fieldNamed(view, name)});
  }

  static size_t fieldNamed(const ViewerWindow& view, const std::string& name) {
    const auto& fields = view.renderer_.fields();
    const auto found = std::find_if(fields.begin(), fields.end(), [&name](const auto& field) {
      return field.field.name == name;
    });
    return static_cast<size_t>(std::distance(fields.begin(), found));
  }

  // The widget point showing world point (x, y, 0) in the first tile.
  static QPointF widgetPointAt(const ViewerWindow& view, double x, double y) {
    vtkRenderer* renderer = view.renderer_.getRenderer();
    if (!renderer) {
      qFatal("The viewer test needs a renderer in the first tile");
    }
    renderer->SetWorldPoint(x, y, 0.0, 1.0);
    renderer->WorldToDisplay();
    const double* display = renderer->GetDisplayPoint();
    const double scale = view.vtkWidget_->devicePixelRatioF();
    return {display[0] / scale, view.vtkWidget_->height() - display[1] / scale};
  }

  // A zero-filled voxel grid in voxel coordinates.
  static LoadedVolume volume(VolumeKind kind,
                             int scalarType,
                             const std::array<int, 3>& dims,
                             std::vector<double> labels) {
    auto image = vtkSmartPointer<vtkImageData>::New();
    image->SetDimensions(dims.data());
    image->AllocateScalars(scalarType, 1);
    image->GetPointData()->GetScalars()->Fill(0.0);
    return {
        {kind, image, vtkSmartPointer<vtkMatrix4x4>::New(), std::move(labels)}, "volume.nii", 0};
  }

  // A 6-voxel cube of zeros holding a smaller cube of ones.
  static QString writeNifti(const QTemporaryDir& directory, const QString& name, int type) {
    const LoadedVolume cube = volume(VolumeKind::Labels, type, {6, 6, 6}, {});
    for (int z = 2; z < 4; ++z) {
      for (int y = 2; y < 4; ++y) {
        for (int x = 2; x < 4; ++x) {
          cube.volume.image->SetScalarComponentFromDouble(x, y, z, 0, 1.0);
        }
      }
    }
    const QString path = directory.filePath(name);
    vtkNew<vtkNIFTIImageWriter> writer;
    writer->SetInputData(cube.volume.image);
    writer->SetFileName(path.toUtf8().constData());
    writer->Write();
    return path;
  }

  QTemporaryDir configHome_;

  // One dab with the selected label. The stroke stays open.
  static void paint(ViewerWindow& view) {
    if (!view.annotating()) {
      view.toggleBrush();
    }
    view.strokeValue_ = view.selection_->value;
    view.paintCells(view.brushCells(widgetPointAt(view, 0.33, 0.27)));
  }

private slots:
  void initTestCase() {
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    // Keeps the replace confirmation's setting out of the user's settings, which are
    // the registry or a plist rather than a file on Windows and macOS.
    QVERIFY(configHome_.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, configHome_.path());
  }

  void extensionWaitsForAnotherQuestion() {
    QTemporaryDir installed;
    QVERIFY(installed.isValid());
    QVERIFY(qputenv("VV_EXTENSION_DIR", installed.path().toUtf8()));
    QVERIFY(QDir(installed.path()).mkdir("sample"));
    for (const QString& mode :
         {QStringLiteral("copy"), QStringLiteral("fail"), QStringLiteral("stale")}) {
      QFile manifest(installed.filePath("sample/vv-extension.json"));
      QVERIFY(manifest.open(QIODevice::WriteOnly));
      QJsonArray command{QCoreApplication::applicationFilePath(), "transform", mode};
      manifest.write(QJsonDocument(QJsonObject{{"name", "sample"}, {"command", command}}).toJson());
      manifest.close();

      vtkNew<CountingWindow> window;
      auto view = viewer(window, testMeshes(1), {});
      setupExtensions(*view);
      QAction* run = nullptr;
      for (auto* action : view->actions()) {
        if (action->text() == "Run extension: sample")
          run = action;
      }
      QVERIFY(run);
      run->trigger();
      QVERIFY(!run->isEnabled());
      auto* cancel = view->notice().findChild<QToolButton*>();
      QVERIFY(cancel && cancel->isEnabled());
      QTimer::singleShot(5000, view.get(), [window = view.get()] {
        if (auto* card = window->findChild<QWidget*>("question"))
          QTest::keyClick(card, Qt::Key_Escape);
      });
      QTimer answer;
      connect(&answer, &QTimer::timeout, view.get(), [&] {
        if (!cancel->isEnabled() && answerQuestion(view.get(), "Continue"))
          answer.stop();
      });
      answer.start(10);
      if (mode == "stale")
        view->activeMesh()->Modified();
      QCOMPARE(ask(view.get(), "Busy?", {}, "Continue"), Answer::Primary);
      QVERIFY(!run->isEnabled());
      bool answered = false;
      connect(&answer, &QTimer::timeout, view.get(), [&] {
        answered = answerQuestion(view.get(), mode == "fail" ? "Close" : "Show");
        if (answered)
          answer.stop();
      });
      answer.start();
      QTRY_VERIFY(run->isEnabled());
      QCOMPARE(answered, mode != "stale");
      QCOMPARE(view->isWindowModified(), mode == "copy");
      if (mode == "stale")
        QVERIFY(view->notice().text().contains("mesh changed"));
    }
  }

  void manageExtensionsInPlace() {
    const auto installed = configHome_.filePath("installed");
    QVERIFY(qputenv("VV_EXTENSION_DIR", installed.toUtf8()));
    QTemporaryDir project;
    QVERIFY(project.isValid());
    QFile manifest(project.filePath("vv-extension.json"));
    QVERIFY(manifest.open(QIODevice::WriteOnly));
    manifest.write(R"({"name":"sample","command":["unused"]})");
    manifest.close();

    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(1), {});
    setupExtensions(*view);
    const auto action = [&view](const QString& name) -> QAction* {
      for (auto* item : view->actions()) {
        if (item->text() == name)
          return item;
      }
      return nullptr;
    };
    auto* manage = action("Manage extensions…");
    QVERIFY(manage);
    QLineEdit previous(view.get());
    previous.setFocus();
    QCOMPARE(view->focusWidget(), &previous);
    manage->trigger();
    auto* sheet = view->findChild<QWidget*>("extensions");
    auto* source = view->findChild<QLineEdit*>("extensionSource");
    QVERIFY(sheet && !sheet->isHidden() && source);
    const auto installedNames = [sheet]() {
      QStringList names;
      for (const QLabel* name : sheet->findChildren<QLabel*>("sheetName")) {
        names << name->text();
      }
      return names;
    };
    QVERIFY(installedNames().isEmpty());
    source->setText(project.path());
    QTest::keyPress(source, Qt::Key_Return);
    QTest::keyRelease(source, Qt::Key_Return);
    QTRY_COMPARE(installedNames(), QStringList{"sample"});
    QVERIFY(action("Run extension: sample"));

    for (bool confirm : {false, true}) {
      QPushButton* remove = nullptr;
      for (QPushButton* button : sheet->findChildren<QPushButton*>()) {
        if (button->accessibleName() == QStringLiteral("Remove sample")) {
          remove = button;
        }
      }
      QVERIFY(remove && remove->isEnabled());
      QTimer::singleShot(0, view.get(), [remove, confirm]() {
        QVERIFY(answerQuestion(remove, confirm ? "Remove" : "Cancel"));
      });
      remove->click();
      QTRY_VERIFY(source->isEnabled());
      QCOMPARE(action("Run extension: sample") == nullptr, confirm);
    }
    QCOMPARE(action("Manage extensions…"), manage);
    QVERIFY(installedNames().isEmpty() && manifest.exists());
    // Triggering the command again while open must preserve the original focus target.
    manage->trigger();
    QTest::keyClick(source, Qt::Key_Escape);
    QVERIFY(sheet->isHidden());
    QCOMPARE(view->focusWidget(), &previous);
    view->vtkWidget_->setFocus();
    manage->trigger();
    QVERIFY(!sheet->isHidden());
    QTest::keyClick(source, Qt::Key_Escape);
    QCOMPARE(view->focusWidget(), view->vtkWidget_);
  }

  // A label map on a grid shifted one voxel in x lands on the intensity grid by world
  // position; outlines keep only voxels whose in-plane neighbours differ.
  void volumeSceneResamplesLabelsOntoReference() {
    const LoadedVolume intensity = volume(VolumeKind::Intensity, VTK_FLOAT, {6, 6, 6}, {});
    const LoadedVolume labels = volume(VolumeKind::Labels, VTK_UNSIGNED_CHAR, {6, 6, 6}, {7.0});
    labels.volume.toWorld->SetElement(0, 3, 1.0);
    for (int z = 0; z < 6; ++z) {
      for (int y = 1; y < 5; ++y) {
        for (int x = 0; x < 4; ++x) {
          labels.volume.image->SetScalarComponentFromDouble(x, y, z, 0, 7.0);
        }
      }
    }

    VolumeScene scene({intensity, labels}, {{1.0, 0.0, 0.0}});
    QVERIFY(scene.intensity() == intensity.volume.image.GetPointer());
    QVERIFY(scene.hasLabels());

    vtkNew<vtkImageData> slice;
    const auto at = [&slice](int x, int y) {
      return static_cast<int>(slice->GetScalarComponentAsDouble(x, y, 2, 0));
    };
    scene.setOutline(false);
    scene.labelSlice(2, 2, slice);
    QCOMPARE(at(0, 2), 0);
    QCOMPARE(at(1, 2), 1);
    QCOMPARE(at(3, 2), 1);
    QCOMPARE(at(4, 2), 1);
    QCOMPARE(at(5, 2), 0);
    QCOMPARE(at(2, 0), 0);
    scene.setOutline(true);
    scene.labelSlice(2, 2, slice);
    QCOMPARE(at(1, 2), 1);
    QCOMPARE(at(2, 2), 0);
    QCOMPARE(at(2, 1), 1);

    QVERIFY(scene.setCursor({-5, 99, 2}));
    QCOMPARE(scene.cursor(), (std::array<int, 3>{0, 5, 2}));
    QVERIFY(!scene.setCursor({0, 5, 2}));
    QCOMPARE(scene.worldToVoxel({2.4, -3.0, 9.0}), (std::array<int, 3>{2, 0, 5}));
  }

  // An edge-on view of a single plane still shows one voxel of thickness.
  void singlePlaneHasThickness() {
    const LoadedVolume mask = volume(VolumeKind::Labels, VTK_UNSIGNED_CHAR, {20, 20, 1}, {1.0});
    mask.volume.image->GetPointData()->GetScalars()->Fill(1.0);
    VolumeScene scene({mask}, {{1.0, 0.0, 0.0}});
    for (const auto orientation : {SliceOrientation::Coronal, SliceOrientation::Sagittal}) {
      SliceView view(scene, orientation, nullptr);
      auto* renderer = view.renderWindow()->GetRenderers()->GetFirstRenderer();
      const double* bounds = renderer->ComputeVisiblePropBounds();
      QCOMPARE(bounds[4], -0.5);
      QCOMPARE(bounds[5], 0.5);
    }
  }

  // Where label maps overlap, hiding the top part uncovers the one beneath, outlined as if
  // it were alone. The second map lies on another grid.
  void hiddenPartUncoversOverlap() {
    const LoadedVolume below = volume(VolumeKind::Labels, VTK_UNSIGNED_CHAR, {6, 6, 6}, {1.0});
    LoadedVolume above = volume(VolumeKind::Labels, VTK_SHORT, {5, 6, 6}, {1.0});
    above.firstPart = 1;
    above.volume.toWorld->SetElement(0, 3, 1.0);
    for (int z = 0; z < 6; ++z) {
      for (int y = 1; y < 4; ++y) {
        for (int x = 1; x < 4; ++x) {
          below.volume.image->SetScalarComponentFromDouble(x, y, z, 0, 1.0);
          above.volume.image->SetScalarComponentFromDouble(x, y, z, 0, 1.0);
        }
      }
    }
    VolumeScene scene({below, above}, {{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}});
    scene.setOutline(false);
    const auto row = [&scene] {
      vtkNew<vtkImageData> slice;
      scene.labelSlice(2, 2, slice);
      QString ids;
      for (int x = 0; x < 6; ++x) {
        ids += QString::number(static_cast<int>(slice->GetScalarComponentAsDouble(x, 2, 2, 0)));
      }
      return ids;
    };
    QCOMPARE(row(), QStringLiteral("012220"));
    scene.setPartVisible(1, false);
    QCOMPARE(row(), QStringLiteral("011100"));
    scene.setOutline(true);
    QCOMPARE(row(), QStringLiteral("010100"));
    scene.setPartVisible(1, true);
    scene.setPartVisible(0, false);
    QCOMPARE(row(), QStringLiteral("002020"));
  }

  // At about two pixels a voxel, a click still picks the voxel under the pointer.
  void sliceViewClickPicksVoxelUnderPointer() {
    VolumeScene scene({volume(VolumeKind::Intensity, VTK_FLOAT, {4, 200, 4}, {})}, {});
    SliceView view(scene, SliceOrientation::Axial, nullptr);
    view.renderWindow()->SetSize(view.width(), view.height());
    vtkRenderer* renderer = view.renderWindow()->GetRenderers()->GetFirstRenderer();

    for (int y = 0; y < 200; ++y) {
      renderer->SetWorldPoint(2.0, y, scene.cursor()[2], 1.0);
      renderer->WorldToDisplay();
      const double* display = renderer->GetDisplayPoint();
      QTest::mouseClick(&view,
                        Qt::LeftButton,
                        Qt::NoModifier,
                        QPoint(static_cast<int>(std::lround(display[0])),
                               view.height() - 1 - static_cast<int>(std::lround(display[1]))));
      QCOMPARE(scene.cursor(), (std::array<int, 3>{2, y, 2}));
    }
  }

  // Added to a volume, a segmentation is drawn over it and the cursor stays.
  void segmentationJoinsVolume() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeNifti(directory, "labels.nii", VTK_UNSIGNED_CHAR);
    MeshLoadResult load;
    load.ok = true;
    load.volumes.push_back(volume(VolumeKind::Intensity, VTK_FLOAT, {6, 6, 6}, {}));
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), {});
    QVERIFY(view->layersAction_->isEnabled());
    QVERIFY(!view->fillAction_->isEnabled());
    const std::vector<SliceView*> slices = view->sliceViews_;
    view->volumeScene_->setCursor({2, 3, 2});

    view->addSegmentation(writeNifti(directory, "ct.nii", VTK_FLOAT));
    QVERIFY(view->notice().text().contains("ct.nii"));
    QVERIFY(view->load_.meshes.meshes.empty() && !view->volumeScene_->hasLabels());

    for (size_t added = 1; added <= 2; ++added) {
      view->addSegmentation(path);
      QCOMPARE(view->load_.meshes.groups.size(), size_t{1});
      QCOMPARE(view->renderer_.panes().front().meshes.size(), added);
      vtkNew<vtkImageData> slice;
      view->volumeScene_->labelSlice(2, 2, slice);
      QCOMPARE(slice->GetScalarComponentAsDouble(2, 2, 2, 0), static_cast<double>(added));
    }
    QVERIFY(view->fillAction_->isEnabled());
    QCOMPARE(view->sliceViews_, slices);
    QCOMPARE(view->volumeScene_->cursor(), (std::array<int, 3>{2, 3, 2}));
  }

  // Added to meshes side by side, it opens slice views and gathers every file in one pane.
  void segmentationJoinsMeshes() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeNifti(directory, "segmentation.nii", VTK_UNSIGNED_CHAR);
    writeNifti(directory, "volume.nii", VTK_FLOAT);
    auto load = testMeshes(2);
    load.temporal = std::make_shared<TestTemporalSource>(load.meshes.meshes.front());
    load.meshes.meshes.back()->GetPointData()->Initialize();
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), {});
    view->setActivePane(1);
    view->showFrame(1);
    const size_t fields = view->renderer_.fields().size();
    QVERIFY(fields > 1 && view->linkAction_);

    view->setWindowModified(true);
    view->addSegmentation(path);
    QCOMPARE(view->load_.meshes.meshes.size(), size_t{2});
    view->setWindowModified(false);
    view->addSegmentation(path);

    QCOMPARE(view->renderer_.panes().size(), size_t{1});
    QCOMPARE(view->renderer_.panes().front().meshes.size(), size_t{3});
    QCOMPARE(view->sliceViews_.size(), size_t{3});
    QVERIFY(view->volumeScene_->intensity());
    QVERIFY(view->playbackBar_ && view->currentPlaybackStep_ == 1);
    // Playback had dropped the fields it was not showing.
    QCOMPARE(view->renderer_.fields().size(), fields);
    QVERIFY(!view->linkAction_);
    QCOMPARE(view->windowTitle(), QStringLiteral("mesh.vtp[*] - vv"));
    QVERIFY(!view->brushAction_->isEnabled());
  }

  // Rebuilding the panes needs every field of the frame, so without it nothing changes.
  void unreadableFrameKeepsTheView() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeNifti(directory, "labels.nii", VTK_UNSIGNED_CHAR);
    auto load = testMeshes(2);
    const auto source = std::make_shared<TestTemporalSource>(load.meshes.meshes.front());
    load.temporal = source;
    // Fields that only the time series could bring back.
    load.meshes.meshes.back()->GetPointData()->Initialize();
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), {});
    view->showFrame(1);
    const size_t fields = view->renderer_.fields().size();
    const PlaybackBar* bar = view->playbackBar_;
    vtkDataSet* second = view->load_.meshes.meshes.back();

    source->readable = false;
    view->addSegmentation(path);
    QVERIFY(view->notice().text().contains("mesh.vtp"));
    view->setActivePane(1);
    view->applyResult(testMeshes(1).meshes.meshes.front(), {}, "normals");
    QCOMPARE(view->load_.meshes.meshes.size(), size_t{2});
    QCOMPARE(view->load_.meshes.meshes.back().GetPointer(), second);
    QCOMPARE(view->renderer_.panes().size(), size_t{2});
    QCOMPARE(view->renderer_.fields().size(), fields);
    QCOMPARE(view->playbackBar_, bar);
    QVERIFY(!view->volumeScene_ && !view->isWindowModified());

    source->readable = true;
    view->addSegmentation(path);
    QCOMPARE(view->renderer_.panes().front().meshes.size(), size_t{3});
    QCOMPARE(view->renderer_.fields().size(), fields);
  }

  // Gray would hide a label's outline on a gray volume.
  void partsOverVolumeAreNotGray() {
    vtkNew<CountingWindow> window;
    MeshLoadResult load = testMeshes(1);
    load.volumes.push_back(volume(VolumeKind::Intensity, VTK_FLOAT, {4, 4, 4}, {}));
    auto view = viewer(window, std::move(load), {});
    const auto& rgb = view->partColors_.front();
    QVERIFY(*std::max_element(rgb.begin(), rgb.end()) - *std::min_element(rgb.begin(), rgb.end()) >
            0.5);
  }

  // Zoomed in, a drag moves the image, a click the crosshair, and Shift+drag the crosshair.
  void zoomedSliceViewMoves() {
    VolumeScene scene({volume(VolumeKind::Intensity, VTK_FLOAT, {101, 101, 5}, {})}, {});
    SliceView view(scene, SliceOrientation::Axial, nullptr);
    view.resize(400, 400);
    view.renderWindow()->SetSize(400, 400);
    vtkRenderer* renderer = view.renderWindow()->GetRenderers()->GetFirstRenderer();
    const auto show = [&view](int width, int height) {
      const QSize old = view.size();
      view.resize(width, height);
      QResizeEvent resized(view.size(), old);
      QApplication::sendEvent(&view, &resized);
    };
    show(400, 400);
    // Where a voxel of the shown slice is in the view.
    const auto at = [&](double x, double y) {
      renderer->SetWorldPoint(x, y, scene.cursor()[2], 1.0);
      renderer->WorldToDisplay();
      return QPoint(static_cast<int>(std::lround(renderer->GetDisplayPoint()[0])),
                    400 - static_cast<int>(std::lround(renderer->GetDisplayPoint()[1])));
    };
    const auto scroll = [&view](const QPoint& pos, int delta, Qt::KeyboardModifiers modifiers) {
      QWheelEvent wheel(pos,
                        view.mapToGlobal(pos),
                        {},
                        {0, delta},
                        Qt::NoButton,
                        modifiers,
                        Qt::NoScrollPhase,
                        false);
      QApplication::sendEvent(&view, &wheel);
    };
    const auto near = [](const QPoint& a, const QPoint& b) {
      return (a - b).manhattanLength() <= 3;
    };
    connect(&view, &SliceView::sceneChanged, &view, &SliceView::refresh);

    const QPoint pointer = at(30, 60);
    for (int turn = 0; turn < 10; ++turn) {
      scroll(pointer, 120, Qt::ControlModifier);
    }
    QVERIFY((at(30, 60) - at(31, 60)).x() > 15); // patient left is on screen right
    QVERIFY(near(at(30, 60), pointer));

    const auto cursor = scene.cursor();
    const QPoint moved = pointer + QPoint(60, 40);
    sendDrag(view, Qt::LeftButton, pointer, moved);
    QVERIFY(near(at(30, 60), moved));
    QCOMPARE(scene.cursor(), cursor);

    // Changing slice, by wheel or slider, leaves the view off the crosshair.
    scroll(moved, 120, Qt::NoModifier);
    view.findChild<QSlider*>()->setValue(1);
    QCOMPARE(scene.cursor(), (std::array<int, 3>{cursor[0], cursor[1], 1}));
    QVERIFY(near(at(30, 60), moved));

    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, at(31, 61));
    QCOMPARE(scene.cursor(), (std::array<int, 3>{31, 61, 1}));
    const QPoint target = at(28, 58);
    sendDrag(view, Qt::LeftButton, at(31, 61), target, Qt::ShiftModifier);
    QCOMPARE(scene.cursor(), (std::array<int, 3>{28, 58, 1}));

    // Moved out of sight elsewhere, the crosshair comes back into view.
    QVERIFY(!view.rect().contains(at(90, 10)));
    scene.setCursor({90, 10, 1});
    view.refresh();
    QVERIFY(view.rect().contains(at(90, 10)));

    // However far a drag goes, the image stays under the view.
    for (int drag = 0; drag < 9; ++drag) {
      sendDrag(view, Qt::MiddleButton, {10, 10}, {390, 390});
    }
    QVERIFY(at(100, 100).x() <= 12 && at(100, 100).y() <= 12);

    QTest::keyClick(&view, Qt::Key_0);
    QVERIFY(view.rect().contains(at(0, 0)) && view.rect().contains(at(100, 100)));
  }

  // The bounding box of a tilted slice has corners without image, where a view could get lost.
  void tiltedSliceStaysInView() {
    const LoadedVolume tilted = volume(VolumeKind::Intensity, VTK_FLOAT, {101, 61, 5}, {});
    const double angle = 30.0 * std::acos(-1.0) / 180.0;
    tilted.volume.toWorld->SetElement(0, 0, std::cos(angle));
    tilted.volume.toWorld->SetElement(0, 1, -std::sin(angle));
    tilted.volume.toWorld->SetElement(1, 0, std::sin(angle));
    tilted.volume.toWorld->SetElement(1, 1, std::cos(angle));
    VolumeScene scene({tilted}, {});
    SliceView view(scene, SliceOrientation::Axial, nullptr);
    view.resize(400, 400);
    view.renderWindow()->SetSize(400, 400);
    QResizeEvent resized(view.size(), {});
    QApplication::sendEvent(&view, &resized);
    connect(&view, &SliceView::sceneChanged, &view, &SliceView::refresh);
    sendGesture(view, Qt::ZoomNativeGesture, 5.0);

    vtkRenderer* renderer = view.renderWindow()->GetRenderers()->GetFirstRenderer();
    for (const QPoint& far : {QPoint(390, 390), QPoint(-370, 390), QPoint(390, -370)}) {
      for (int drag = 0; drag < 9; ++drag) {
        sendDrag(view, Qt::MiddleButton, {10, 10}, far);
      }
      const double* centre = renderer->GetActiveCamera()->GetFocalPoint();
      const double x = std::cos(angle) * centre[0] + std::sin(angle) * centre[1];
      const double y = std::cos(angle) * centre[1] - std::sin(angle) * centre[0];
      QVERIFY2(x > 0.0 && x < 100.0 && y > 0.0 && y < 60.0,
               qPrintable(QStringLiteral("%1, %2").arg(x).arg(y)));
    }

    // Wherever the crosshair goes from there, the view follows.
    for (const int x : {0, 50, 100}) {
      for (const int y : {0, 30, 60}) {
        QVERIFY(scene.setCursor({x, y, 2}));
        view.refresh();
        const auto world = scene.voxelToWorld({static_cast<double>(x), static_cast<double>(y), 2});
        renderer->SetWorldPoint(world[0], world[1], world[2], 1.0);
        renderer->WorldToDisplay();
        const double* at = renderer->GetDisplayPoint();
        QVERIFY(at[0] >= 0.0 && at[0] <= 400.0 && at[1] >= 0.0 && at[1] <= 400.0);
      }
    }
  }

  // With few slices, the handle can land away from the pointer that pressed the track.
  void sliceSliderDragsFromItsTrack() {
    VolumeScene scene({volume(VolumeKind::Intensity, VTK_FLOAT, {6, 6, 5}, {})}, {});
    SliceView view(scene, SliceOrientation::Axial, nullptr);
    view.resize(400, 400);
    QResizeEvent resized(view.size(), {});
    QApplication::sendEvent(&view, &resized);
    auto* slider = view.findChild<QSlider*>();
    slider->ensurePolished();
    const int x = slider->width() / 2;
    const int bottom = slider->height() - 1;
    for (int y = 0; y <= bottom; y += 5) {
      QTest::mouseClick(slider, Qt::LeftButton, Qt::NoModifier, {x, y});
      QVERIFY(qAbs(slider->value() - 4.0 * (bottom - y) / bottom) < 0.6);
      sendDrag(*slider, Qt::LeftButton, {x, y}, {x, bottom});
      QCOMPARE(slider->value(), 0);
      sendDrag(*slider, Qt::LeftButton, {x, y}, {x, 0});
      QCOMPARE(slider->value(), 4);
    }
    QCOMPARE(scene.cursor()[2], 4);
  }

  // Two fingers move a zoomed image, also while they pinch, and step slices otherwise.
  void sliceViewFollowsTrackpad() {
    VolumeScene scene({volume(VolumeKind::Intensity, VTK_FLOAT, {101, 101, 50}, {})}, {});
    SliceView view(scene, SliceOrientation::Axial, nullptr);
    view.resize(400, 400);
    view.renderWindow()->SetSize(400, 400);
    QResizeEvent resized(view.size(), {});
    QApplication::sendEvent(&view, &resized);
    connect(&view, &SliceView::sceneChanged, &view, &SliceView::refresh);
    vtkCamera* camera = view.renderWindow()->GetRenderers()->GetFirstRenderer()->GetActiveCamera();
    const double fit = camera->GetParallelScale();
    const auto slice = [&scene]() { return scene.cursor()[2]; };
    const auto across = [camera]() { return camera->GetFocalPoint()[0]; };
    const auto scroll = [&view](Qt::ScrollPhase phase,
                                const QPoint& pixels,
                                Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
      QWheelEvent wheel(QPointF(200, 200),
                        view.mapToGlobal(QPoint(200, 200)),
                        pixels,
                        pixels * 2,
                        Qt::NoButton,
                        modifiers,
                        phase,
                        false);
      QApplication::sendEvent(&view, &wheel);
    };

    const int start = slice();
    scroll(Qt::ScrollBegin, {0, 60});
    QCOMPARE(slice(), start + 1);

    // The scroll under way moves the image once a pinch starts.
    sendGesture(view, Qt::ZoomNativeGesture, 3.0);
    const double centre = across();
    QVERIFY(qAbs(camera->GetParallelScale() - fit / 4.0) < 1e-6 * fit);
    scroll(Qt::ScrollUpdate, {30, 60});
    QCOMPARE(slice(), start + 1);
    QVERIFY(qAbs(qAbs(across() - centre) - 30.0 * 2.0 * camera->GetParallelScale() / 400.0) < 1e-6);

    // Shift steps slices, through the momentum after the key is released.
    const double moved = across();
    scroll(Qt::ScrollBegin, {0, 60}, Qt::ShiftModifier);
    scroll(Qt::ScrollMomentum, {0, 60});
    QCOMPARE(slice(), start + 3);
    QCOMPARE(across(), moved);

    // Without Shift the image moves; momentum keeps moving it after a fit.
    scroll(Qt::ScrollBegin, {-10, 0});
    QVERIFY(across() != moved);
    sendGesture(view, Qt::SmartZoomNativeGesture, 0.0);
    QCOMPARE(camera->GetParallelScale(), fit);
    scroll(Qt::ScrollMomentum, {0, 60});
    QCOMPARE(slice(), start + 3);
    sendGesture(view, Qt::SmartZoomNativeGesture, 0.0);
    QVERIFY(camera->GetParallelScale() < fit);
    sendGesture(view, Qt::SmartZoomNativeGesture, 0.0);

    // Ctrl zooms, also after the key is released. A new scroll decides again.
    scroll(Qt::ScrollBegin, {0, 60}, Qt::ControlModifier);
    const double zoomed = camera->GetParallelScale();
    QVERIFY(zoomed < fit);
    scroll(Qt::ScrollUpdate, {0, 60});
    const double further = camera->GetParallelScale();
    QVERIFY(further < zoomed);
    scroll(Qt::ScrollMomentum, {0, 60});
    QVERIFY(camera->GetParallelScale() < further);
    QCOMPARE(slice(), start + 3);
    scroll(Qt::ScrollBegin, {0, 60}, Qt::ShiftModifier);
    QCOMPARE(slice(), start + 4);
  }

  // In a view wider than the volume and away from the window's corner.
  void pinchKeepsThePointUnderThePointer() {
    VolumeScene scene({volume(VolumeKind::Intensity, VTK_FLOAT, {101, 101, 5}, {})}, {});
    QWidget window;
    SliceView view(scene, SliceOrientation::Axial, &window);
    view.setGeometry(300, 200, 600, 300);
    view.renderWindow()->SetSize(600, 300);
    QResizeEvent resized(view.size(), {});
    QApplication::sendEvent(&view, &resized);
    vtkRenderer* renderer = view.renderWindow()->GetRenderers()->GetFirstRenderer();
    const QPoint pointer(370, 90);
    const auto under = [&]() {
      renderer->SetDisplayPoint(pointer.x(), 300 - pointer.y(), 0.0);
      renderer->DisplayToWorld();
      return QPointF(renderer->GetWorldPoint()[0], renderer->GetWorldPoint()[1]);
    };
    const QPointF start = under();
    for (const double change : {0.2, 0.2, 0.5, 1.0, -0.1, 0.4}) {
      sendGesture(view, Qt::ZoomNativeGesture, change, pointer);
      const QPointF drift = under() - start;
      QVERIFY2(drift.manhattanLength() < 0.01,
               qPrintable(QString::number(drift.manhattanLength())));
    }
  }

  void pinchZoomsTheMeshView() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(1), {});
    vtkCamera* camera = view->renderer_.getRenderer()->GetActiveCamera();
    const double distance = camera->GetDistance();
    const double angle = camera->GetViewAngle();
    sendGesture(*view->vtkWidget_, Qt::RotateNativeGesture, 20.0);
    QCOMPARE(camera->GetDistance(), distance);
    sendGesture(*view->vtkWidget_, Qt::ZoomNativeGesture, 0.5);
    QVERIFY(camera->GetDistance() < distance || camera->GetViewAngle() < angle);

    // What lies under a pointer that stays, and where a pinned card goes, both change.
    const QPoint pointer = widgetPointAt(*view, 0.4, 0.4).toPoint();
    view->probeAction_->setChecked(true);
    sendGesture(*view->vtkWidget_, Qt::ZoomNativeGesture, 0.1, pointer);
    QVERIFY(view->probeTimer_->isActive());
    QCOMPARE(view->probePos_, QPointF(pointer));
    view->pinProbe(pointer);
    view->probeTimer_->stop();
    sendGesture(*view->vtkWidget_, Qt::ZoomNativeGesture, 0.1, pointer);
    QVERIFY(view->probeTimer_->isActive());
  }

  void sliceViewEnlarges() {
    vtkNew<CountingWindow> window;
    MeshLoadResult load = testMeshes(1);
    load.volumes.push_back(volume(VolumeKind::Intensity, VTK_FLOAT, {4, 4, 4}, {}));
    auto view = viewer(window, std::move(load), {});
    SliceView* coronal = view->sliceViews_[1];
    const auto shown = [&view]() {
      return std::count_if(view->sliceViews_.begin(),
                           view->sliceViews_.end(),
                           [](const SliceView* slice) { return !slice->isHidden(); });
    };
    const auto width = [&view, coronal]() {
      view->centralWidget()->layout()->invalidate(); // an unshown window defers its resize
      view->centralWidget()->layout()->activate();
      return coronal->parentWidget()->width();
    };
    const QSize size = view->centralWidget()->size();
    const int before = width();
    QTest::mouseDClick(coronal, Qt::LeftButton);
    QCOMPARE(shown(), 1);
    QVERIFY(width() > before);
    QVERIFY(!view->vtkWidget_->isHidden());

    // An open panel of the rail still fits in the 3-D view.
    const std::vector<std::pair<QAction*, QWidget*>> panels{
        {view->layersAction_, view->layersPanel_},
        {view->colorAction_, view->colorPanel_},
        {view->styleAction_, view->stylePanel_}};
    for (const int available : {720, 1300}) {
      view->centralWidget()->resize(available, 800);
      const int alone = width();
      QVERIFY(alone > available / 2);
      for (const auto& [open, panel] : panels) {
        open->setChecked(true);
        QVERIFY(width() < alone);
        view->onViewportResize();
        QVERIFY(view->vtkWidget_->rect().contains(panel->geometry()));
        open->setChecked(false);
      }
    }
    view->centralWidget()->resize(size);

    // An unshown window dispatches no shortcuts.
    for (QAction* action : view->actions()) {
      if (action->shortcut() == QKeySequence(Qt::Key_Escape))
        action->trigger();
    }
    QCOMPARE(shown(), 3);
    QCOMPARE(width(), before);
  }

  // A focused slice view keeps the viewer's own keys.
  void sliceViewKeepsViewerKeys() {
    vtkNew<CountingWindow> window;
    MeshLoadResult load = testMeshes(1);
    load.volumes.push_back(volume(VolumeKind::Intensity, VTK_FLOAT, {4, 4, 4}, {}));
    auto view = viewer(window, std::move(load), {});
    QCOMPARE(view->sliceViews_.size(), size_t{3});
    const std::vector<size_t> before = view->renderer_.panes().front().shown;

    QTest::keyClick(view->sliceViews_.front(), Qt::Key_Space);

    QVERIFY(view->renderer_.panes().front().shown != before);
  }

  void windowTitle_data() {
    QTest::addColumn<QString>("source");
    QTest::addColumn<int>("files");
    QTest::addColumn<QString>("title");
    QTest::addColumn<QString>("documentPath");

    QTest::newRow("relative") << QStringLiteral("mesh.vtp") << 1
                              << QStringLiteral("mesh.vtp[*] - vv")
                              << QFileInfo("mesh.vtp").absoluteFilePath();
    QTest::newRow("nested") << QStringLiteral("models/heart.vtk") << 1
                            << QStringLiteral("heart.vtk[*] - vv")
                            << QFileInfo("models/heart.vtk").absoluteFilePath();
    QTest::newRow("absolute") << QStringLiteral("/data/heart.vtk") << 1
                              << QStringLiteral("heart.vtk[*] - vv")
                              << QFileInfo("/data/heart.vtk").absoluteFilePath();
    QTest::newRow("unicode") << QStringLiteral("models/cœur 左.vtk") << 1
                             << QStringLiteral("cœur 左.vtk[*] - vv")
                             << QFileInfo(QStringLiteral("models/cœur 左.vtk")).absoluteFilePath();
    QTest::newRow("stdin") << QStringLiteral("-") << 1 << QStringLiteral("Standard input[*] - vv")
                           << QString();
    QTest::newRow("two-files") << QStringLiteral("models/heart.vtk") << 2
                               << QStringLiteral("heart.vtk + 1 more[*] - vv") << QString();
    QTest::newRow("three-files") << QStringLiteral("models/heart.vtk") << 3
                                 << QStringLiteral("heart.vtk + 2 more[*] - vv") << QString();
    QTest::newRow("stdin-comparison")
        << QStringLiteral("-") << 2 << QStringLiteral("Standard input + 1 more[*] - vv")
        << QString();
    QTest::newRow("unnamed") << QString() << 1 << QStringLiteral("vv[*]") << QString();
  }

  void windowTitle() {
    QFETCH(QString, source);
    QFETCH(int, files);
    QFETCH(QString, title);
    QFETCH(QString, documentPath);
    auto load = testMeshes(files);
    for (auto& name : load.meshes.names) {
      name = source.toUtf8().toStdString();
    }
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), ViewerOptions{});

    QCOMPARE(view->windowTitle(), title);
    QCOMPARE(view->windowFilePath(), documentPath);
    view->setWindowModified(true);
    QVERIFY(view->isWindowModified());
    QCOMPARE(view->windowTitle(), title);
    view->setWindowModified(false);
  }

  void multipartWindowTitle() {
    auto load = testMeshes(2);
    load.meshes.groups = {{"mesh.vtp", {0, 1}}};
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), ViewerOptions{});

    QCOMPARE(view->windowTitle(), QStringLiteral("mesh.vtp[*] - vv"));
    QCOMPARE(view->windowFilePath(), QFileInfo("mesh.vtp").absoluteFilePath());
  }

  void readerCannotOverwriteSourceBySuffix() {
    QTemporaryDir directory;
    QFile source(directory.filePath("vendor.vtk"));
    QVERIFY(source.open(QIODevice::WriteOnly) && source.write("private") == 7);
    source.close();
    auto load = loadMeshes({source.fileName().toStdString()},
                           [](const std::string&, std::string&) -> std::optional<parser::Result> {
                             return parser::Result{testMeshes(1).meshes.meshes};
                           });
    QVERIFY(load.ok);
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), {});
    QVERIFY(view->inPlacePath().isEmpty());
  }

  void extensionResultReusesTheView() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(1);
    load.temporal = std::make_shared<TestTemporalSource>(load.meshes.meshes.front());
    auto view = viewer(window, std::move(load), {});
    auto* viewport = view->vtkWidget_;
    view->renderer_.dolly(1.4);
    // CountingWindow skips the per-frame clipping callback after a zoom.
    view->renderer_.getRenderer()->ResetCameraClippingRange();
    const auto distance = view->renderer_.getRenderer()->GetActiveCamera()->GetDistance();
    QVERIFY(view->playbackBar_);
    view->showFrame(1);
    view->playOrPause(true);
    const auto frame = view->extensionInput();
    QVERIFY(frame);
    QVERIFY(!view->playbackBar_->isPlaying());
    auto* hidden = frame->GetPointData()->GetArray("voltage");
    QVERIFY(hidden);
    QCOMPARE(hidden->GetTuple1(0), 1.0);
    QVERIFY(!view->activeMesh()->GetPointData()->HasArray("voltage"));
    view->openFieldList(0);
    QVERIFY(menuRows(view.get()));

    auto result = testMeshes(1);
    view->applyResult(result.meshes.meshes.front(), {"voltage"}, "segment");
    QVERIFY(!view->playbackBar_);
    QCOMPARE(view->activeMesh(), result.meshes.meshes.front().GetPointer());
    QCOMPARE(view->renderer_.getRenderer()->GetActiveCamera()->GetDistance(), distance);
    QCOMPARE(view->vtkWidget_, viewport);
    QCOMPARE(legendsOf(*view, "voltage").size(), size_t(1));
    paint(*view);
    view->endStroke();
    QVERIFY(!view->undo_.empty());

    auto next = testMeshes(1);
    view->applyResult(next.meshes.meshes.front(), {}, "normals");
    QVERIFY(!view->annotating() && view->undo_.empty());
    paint(*view);
    view->endStroke();
    QVERIFY(!view->undo_.empty());
    QCOMPARE(view->activeMesh(), next.meshes.meshes.front().GetPointer());
  }

  void extensionResultSavesOnClose() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QFile existing(directory.filePath("normals.vtk"));
    QVERIFY(existing.open(QIODevice::WriteOnly) && existing.write("keep") == 4);
    existing.close();

    auto load = testMeshes(1);
    load.usedReader = true;
    load.meshes.names.front() = existing.fileName().toStdString();
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), {});
    auto result = testMeshes(1);
    view->applyResult(result.meshes.meshes.front(), {"voltage"}, "test");
    QCOMPARE(view->renderer_.panes().front().shown,
             std::vector<size_t>{fieldNamed(*view, "voltage")});
    QVERIFY(view->isWindowModified());
    QVERIFY(view->windowFilePath().isEmpty());
    QVERIFY(view->inPlacePath().isEmpty());

    QString choice = "Cancel";
    QString destination;
    int prompts = 0;
    int dialogs = 0;
    QTimer respond;
    connect(&respond, &QTimer::timeout, &respond, [&]() {
      if (answerQuestion(view.get(), choice)) {
        ++prompts;
      } else if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
        ++dialogs;
        if (!destination.isEmpty()) {
          dialog->setFocus(); // A focused filename editor ignores selectFile.
          dialog->selectFile(destination);
        }
        if (destination.isEmpty() || dialog->selectedFiles().value(0) != destination)
          dialog->reject();
        else
          QMetaObject::invokeMethod(dialog, "accept");
      }
    });
    respond.start(10);
    QVERIFY(!view->close());
    QCOMPARE(prompts, 1);
    QCOMPARE(dialogs, 0);
    choice = "Save";
    QVERIFY(!view->close());
    QCOMPARE(dialogs, 1);
    QVERIFY(view->isWindowModified());
    QVERIFY(view->windowFilePath().isEmpty());

    paint(*view);
    destination = directory.filePath("saved.vtk");
    QVERIFY(view->close());
    QCOMPARE(prompts, 3);
    QCOMPARE(dialogs, 2);
    QVERIFY(!view->isWindowModified());
    QCOMPARE(view->inPlacePath(), destination);
    QCOMPARE(view->windowTitle(), QStringLiteral("saved.vtk[*] - vv"));
    QVERIFY(existing.open(QIODevice::ReadOnly));
    QCOMPARE(existing.readAll(), QByteArray("keep"));
    const auto saved = loadMeshes({destination.toStdString()});
    QVERIFY(saved.ok);
    auto* field = saved.meshes.meshes.front()->GetCellData()->GetArray("label");
    QVERIFY(field);
    QCOMPARE(field->GetRange()[1], 1.0);
  }

  void closeDuringStroke() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(1), ViewerOptions{});
    showOnly(*view, "voltage"); // no labels on view, so B starts the cell field "label"
    paint(*view);
    QVERIFY(!view->stroke_.empty());
    QVERIFY(!view->isWindowModified());
    bool prompted = false;
    QTimer::singleShot(
        0, view.get(), [&view, &prompted]() { prompted = answerQuestion(view.get(), "Cancel"); });
    QTimer guard;
    QCloseEvent close;
    view->closeEvent(&close);

    QVERIFY(prompted);
    QVERIFY(!close.isAccepted());
    QVERIFY(view->isWindowModified());
    QVERIFY(view->stroke_.empty());
    QVERIFY(!view->strokeValue_);
    QCOMPARE(view->undo_.size(), size_t(1));

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString snapshot = directory.filePath("snapshot.vtk");
    QVERIFY(writeMesh(view->activeMesh(), "vtk", snapshot));
    QVERIFY(view->isWindowModified());
    const auto exported = loadMeshes({snapshot.toStdString()});
    QVERIFY(exported.ok);
    auto* field = exported.meshes.meshes.front()->GetCellData()->GetArray("label");
    QVERIFY(field);
    QCOMPARE(field->GetRange()[1], 1.0);

    const QString path = directory.filePath("labels.vtp");
    QTimer::singleShot(0, view.get(), [path]() {
      if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
        dialog->selectFile(path);
        QMetaObject::invokeMethod(dialog, "accept");
      }
    });
    connect(&guard, &QTimer::timeout, &guard, []() {
      if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
        dialog->reject();
      }
    });
    QVERIFY(view->saveMesh(ViewerWindow::SaveMode::NewFile));
    QVERIFY(!view->isWindowModified());
    vtkNew<vtkXMLPolyDataReader> saved;
    saved->SetFileName(path.toUtf8().constData());
    saved->Update();
    auto* labels = saved->GetOutput()->GetCellData()->GetArray("label");
    QVERIFY(labels);
    double range[2];
    labels->GetRange(range);
    QCOMPARE(range[1], 1.0);

    QCloseEvent clean;
    view->closeEvent(&clean);
    QVERIFY(clean.isAccepted());
  }

  // Writes the first test mesh as a legacy file with a table on regions, its active
  // scalars, and opens it in a viewer showing regions.
  static std::unique_ptr<ViewerWindow> openLegacy(CountingWindow* window, const QString& path) {
    auto load = testMeshes(1);
    auto* points = load.meshes.meshes.front()->GetPointData();
    vtkNew<vtkLookupTable> table;
    table->SetNumberOfTableValues(20);
    table->Build();
    table->SetTableValue(1, 0.8, 0.1, 0.5, 1.0);
    points->GetArray("regions")->SetLookupTable(table);
    points->SetActiveScalars("regions");
    vtkNew<vtkDataSetWriter> writer;
    writer->SetFileName(path.toUtf8().constData());
    writer->SetInputData(load.meshes.meshes.front());
    if (writer->Write() == 0) {
      return nullptr;
    }
    load.meshes.names = {path.toStdString()};
    load.meshes.groups = {{path.toStdString(), {0}}};
    auto view = viewer(window, std::move(load), ViewerOptions{});
    const auto& fields = view->renderer_.panes().front().fields;
    const auto field = std::find(fields.begin(), fields.end(), fieldNamed(*view, "regions"));
    showAt(*view, 0, static_cast<int>(std::distance(fields.begin(), field)));
    return view;
  }

  // Save confirms replacement, keeping the file's table and leaving
  // other files alone.
  void labelsSaveInPlace() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath("mesh.vtk");
    QFile sibling(path + ".partial");
    QVERIFY(sibling.open(QIODevice::WriteOnly) && sibling.write("keep") == 4);
    sibling.close();
    vtkNew<CountingWindow> window;
    auto view = openLegacy(window, path);
    QVERIFY(view);
    QCOMPARE(view->inPlacePath(), QFileInfo(path).absoluteFilePath());
    // B arms the first label of the field on view: regions' 0.
    auto* regions = view->renderer_.getPrimaryMesh()->GetPointData()->GetArray("regions");
    const vtkIdType zeros = countValue(regions, 0.0);
    auto* legend = singleLegend(*view, "regions");
    QVERIFY(legend);
    auto* save = legend->findChild<QToolButton*>("legendSave");
    QVERIFY(save && save->isHidden());

    paint(*view);
    QVERIFY(view->annotating() && view->selection_->value == 0.0);
    QTimer::singleShot(0, view.get(), [&]() { answerQuestion(view.get(), "Cancel"); });
    QVERIFY(!view->saveMesh(ViewerWindow::SaveMode::InPlace));
    QVERIFY(view->isWindowModified());
    QTimer confirm;
    int replacements = 0;
    connect(&confirm, &QTimer::timeout, this, [&]() {
      if (auto* question = view->findChild<QWidget*>("question")) {
        if (auto* box = question->findChild<QCheckBox*>())
          box->setChecked(true);
        if (answerQuestion(view.get(), "Replace"))
          ++replacements;
      }
    });
    confirm.start(10);
    QVERIFY2(view->saveMesh(ViewerWindow::SaveMode::InPlace), qPrintable(view->notice_->text()));
    QVERIFY(view->notice_->text().startsWith("Saved "));
    const vtkIdType painted = countValue(regions, 0.0);
    QVERIFY(painted > zeros);
    view->undoLabels();
    QCOMPARE(countValue(regions, 0.0), zeros);
    // Undoing a saved stroke is a new unsaved change. Leaving annotation moves
    // the save action back to the legend.
    QVERIFY(view->save_->isEnabled());
    view->toggleBrush();
    QVERIFY(view->isWindowModified() && !save->isHidden());
    QVERIFY(view->saveMesh(ViewerWindow::SaveMode::InPlace));
    QVERIFY(save->isHidden());
    paint(*view);
    view->endStroke();
    view->toggleBrush();
    QTest::mouseClick(save, Qt::LeftButton);
    QVERIFY(!view->isWindowModified());
    QCOMPARE(replacements, 1);
    QCOMPARE(QDir(directory.path()).entryList(QDir::Files | QDir::Hidden),
             QStringList({"mesh.vtk", "mesh.vtk.partial"}));
    QVERIFY(sibling.open(QIODevice::ReadOnly));
    QCOMPARE(sibling.readAll(), QByteArray("keep"));
    vtkNew<vtkDataSetReader> saved;
    saved->SetFileName(path.toUtf8().constData());
    saved->Update();
    auto* table = saved->GetOutput()->GetPointData()->GetScalars()->GetLookupTable();
    QVERIFY(table);
    double rgba[4];
    table->GetTableValue(1, rgba);
    QCOMPARE(rgba[0], 0.8);
    QCOMPARE(countValue(saved->GetOutput()->GetPointData()->GetArray("regions"), 0.0), painted);
    QVERIFY(!saved->GetOutput()->GetFieldData()->GetAbstractArray("regions.labels"));

    // A name is saved with the file and read back with it.
    view->typeLabel(fieldNamed(*view, "regions"), 0, QStringLiteral("0 LA"));
    QVERIFY(view->saveMesh(ViewerWindow::SaveMode::InPlace));
    auto reloaded = loadMeshes({path.toStdString()});
    QVERIFY(reloaded.ok);
    vtkNew<CountingWindow> again;
    auto reopened = viewer(again, std::move(reloaded), ViewerOptions{});
    const std::vector<Label>& labels =
        reopened->renderer_.fields()[fieldNamed(*reopened, "regions")].analysis.labels;
    QCOMPARE(labels.size(), size_t(20));
    QVERIFY(labels.front().value == 0.0 && labels.front().name == "LA");
    showOnly(*reopened, "regions");
    auto* savedLegend = singleLegend(*reopened, "regions");
    QVERIFY(savedLegend && !savedLegend->catEntries_.empty());
    QCOMPARE(savedLegend->catEntries_.front().text(), QStringLiteral("0 LA"));
  }

  void categorySpellingKeepsTheExactIds() {
    auto load = testMeshes(1);
    auto* mesh = load.meshes.meshes.front().GetPointer();
    vtkNew<vtkFloatArray> floats;
    floats->SetName("fractions");
    vtkNew<vtkIntArray> colors;
    colors->SetName("vv_scalar");
    const auto close = std::nextafter(0.1F, 1.0F);
    for (vtkIdType i = 0; i < mesh->GetNumberOfPoints(); ++i) {
      floats->InsertNextValue(i % 2 == 0 ? 0.1F : close);
      colors->InsertNextValue(i % 2 == 0 ? 0 : 0xabcdef + 1);
    }
    mesh->GetPointData()->AddArray(floats);
    mesh->GetPointData()->AddArray(colors);
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), {});
    showOnly(*view, "vv_scalar");
    auto* legend = singleLegend(*view, "vv_scalar");
    QVERIFY(legend && legend->catEntries_.size() == 2);
    QCOMPARE(legend->catEntries_[1].text(), QStringLiteral("#abcdef"));
    legend->editLabel(1, false);
    QCOMPARE(legend->labelEditor_->text().trimmed(), QString::number(0xabcdef + 1));
    QTest::keyClicks(legend->labelEditor_, "roof");
    QTest::keyClick(legend->labelEditor_, Qt::Key_Return);
    QCOMPARE(legend->catEntries_[1].text(), QString::number(0xabcdef + 1) + " roof");
    view->undoLabels();
    QCOMPARE(legend->catEntries_[1].text(), QStringLiteral("#abcdef"));

    showOnly(*view, "fractions");
    const size_t field = fieldNamed(*view, "fractions");
    legend = singleLegend(*view, "fractions");
    QVERIFY(legend && legend->catEntries_.size() == 2);
    QCOMPARE(legend->catEntries_[0].text(), QStringLiteral("0.1"));
    QVERIFY(legend->catEntries_[1].text() != legend->catEntries_[0].text());
    QCOMPARE(view->checkLabel(field, 0, "0.100000002").kind, LabelCheck::Invalid);
    QCOMPARE(view->checkLabel(field, 1, "0.1").kind, LabelCheck::Merges);
    legend->editLabel(0, false);
    QTest::keyClicks(legend->labelEditor_, "scar");
    QTest::keyClick(legend->labelEditor_, Qt::Key_Return);
    QCOMPARE(legend->catEntries_[0].text(), QStringLiteral("0.1 scar"));
    QCOMPARE(floats->GetValue(0), 0.1F);
    QCOMPARE(floats->GetValue(1), close);
    auto* table = view->renderer_.fields()[field].lut.GetPointer();
    QCOMPARE(std::string(table->GetAnnotation(0)), std::string("0.1 scar"));
    const auto labels = storedLabels(mesh, {"fractions", FieldAssociation::Point});
    QVERIFY(labels.size() == 2 && labels[0].value == static_cast<double>(0.1F) &&
            labels[1].value == static_cast<double>(close));
  }

  void labelEditsBatchRendersAndKeepOrder() {
    auto load = testMeshes(1);
    auto* mesh = load.meshes.meshes.front().GetPointer();
    vtkNew<vtkIntArray> ids;
    ids->SetName("ids");
    for (vtkIdType cell = 0; cell < mesh->GetNumberOfCells(); ++cell)
      ids->InsertNextValue(1 + static_cast<int>(cell % 2));
    mesh->GetCellData()->AddArray(ids);
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), {});
    const size_t field = fieldNamed(*view, "ids");
    view->showFields(0, {field, fieldNamed(*view, "voltage")});
    view->toggleBrush();
    QVERIFY(view->regionBorders_);
    auto* lines = view->regionBorders_->lines();
    auto original = lines->GetMTime();
    const auto dataTime = ids->GetMTime();
    const auto& scene = view->renderer_.fields()[field];
    const auto& labels = scene.analysis.labels;
    window->renders = 0;
    view->typeLabel(field, 0, "1 floor");
    QCOMPARE(window->renders, 1);
    QCOMPARE(lines->GetMTime(), original);
    auto* dictionary = mesh->GetFieldData()->GetAbstractArray("ids.labels");
    QVERIFY(dictionary);
    const auto dictionaryTime = dictionary->GetMTime();
    const auto count = scene.analysis.usageOf(1).primary;
    view->strokeValue_ = 2.0;
    view->paintCells({0, 0});
    view->endStroke();
    QCOMPARE(scene.analysis.usageOf(1).primary, count - 1);
    view->undoLabels();
    QCOMPARE(scene.analysis.usageOf(1).primary, count);
    auto* kept = mesh->GetFieldData()->GetAbstractArray("ids.labels");
    QVERIFY(kept);
    QCOMPARE(kept->GetMTime(), dictionaryTime);
    const auto afterStroke = ids->GetMTime();
    QVERIFY(afterStroke > dataTime);
    view->undoLabels();
    QCOMPARE(ids->GetMTime(), afterStroke);
    original = lines->GetMTime();
    for (bool custom : {false, true}) {
      if (custom)
        view->moveLabel(field, 1, 0);
      QCOMPARE(lines->GetMTime(), original);
      view->strokeValue_ = 0.0;
      view->paintCells({0});
      const auto painted = lines->GetMTime();
      QVERIFY(painted > original);
      window->renders = 0;
      view->endStroke();
      QCOMPARE(window->renders, 1);
      QCOMPARE(lines->GetMTime(), painted);
      QVERIFY(labels.size() == 3 && labels[0].value == (custom ? 2 : 0) && labels[1].value == 1 &&
              labels[2].value == (custom ? 0 : 2));
      QCOMPARE(scene.globalRange[0], 0.0);
      QCOMPARE(view->checkLabel(field, custom ? 2 : 0, "5").hint,
               QStringLiteral("1 cell becomes 5."));
      view->undoLabels();
      QCOMPARE(scene.globalRange[0], 1.0);
      QCOMPARE(ids->GetValue(0), 1);
      QCOMPARE(labels.size(), size_t(2));
      original = lines->GetMTime();
    }
  }

  void emptyTextRemainsEditable() {
    auto load = testMeshes(1, 1);
    auto* mesh = load.meshes.meshes.front().GetPointer();
    vtkNew<vtkStringArray> wall;
    wall->SetName("wall");
    wall->InsertNextValue("");
    wall->InsertNextValue("");
    mesh->GetCellData()->AddArray(wall);
    vtkNew<vtkFloatArray> missing;
    missing->SetName("missing");
    missing->SetNumberOfTuples(2);
    missing->FillComponent(0, std::numeric_limits<double>::quiet_NaN());
    mesh->GetCellData()->AddArray(missing);
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), {});
    const size_t field = fieldNamed(*view, "wall");
    QVERIFY(field < view->renderer_.fields().size() && view->labelsEditable(field));
    const auto& numeric = view->renderer_.fields()[fieldNamed(*view, "missing")];
    QVERIFY(!numeric.analysis.categorical && numeric.globalRange[0] < numeric.globalRange[1]);
    const auto& scene = view->renderer_.fields()[field];
    QVERIFY(scene.analysis.labels.empty() && scene.analysis.missing.primary == 2);
    QCOMPARE(scene.globalRange[0], 0.0);
    QCOMPARE(scene.globalRange[1], 1.0);
    showOnly(*view, "wall");
    auto* legend = singleLegend(*view, "wall");
    QVERIFY(legend && legend->editable());
    clickLabel(legend, -1);
    QTest::keyClicks(legend->labelEditor_, "4 roof");
    QTest::keyClick(legend->labelEditor_, Qt::Key_Return);
    QCOMPARE(scene.analysis.labels.size(), size_t(1));
    view->removeLabel(field, 4);
    QVERIFY(view->labelsEditable(field) && scene.analysis.labels.empty());
    view->undoLabels();
    view->toggleBrush();
    QVERIFY(view->annotating() && view->selection_->field == field);
    view->strokeValue_ = 4;
    view->paintCells({0, 1});
    view->endStroke();
    QCOMPARE(scene.analysis.missing.primary, vtkIdType(0));
    view->undoLabels();
    QCOMPARE(scene.analysis.missing.primary, vtkIdType(2));
    QVERIFY(scene.globalRange[0] < scene.globalRange[1]);
    auto file = withTextArrays(mesh);
    auto* text = vtkStringArray::SafeDownCast(file->GetCellData()->GetAbstractArray("wall"));
    QVERIFY(text && text->GetValue(0).empty() && text->GetValue(1).empty());
  }

  void textDictionariesStayWithTheirFiles() {
    auto load = testMeshes(2, 1);
    const ScalarField field{"wall", FieldAssociation::Cell};
    for (size_t index = 0; index < 2; ++index) {
      auto* mesh = load.meshes.meshes[index].GetPointer();
      vtkNew<vtkStringArray> wall;
      wall->SetName("wall");
      wall->InsertNextValue("roof");
      wall->InsertNextValue("roof");
      mesh->GetCellData()->AddArray(wall);
      vtkNew<vtkStringArray> labels;
      labels->SetName("wall.labels");
      labels->InsertNextValue(index ? "7=atrium" : "7=roof");
      labels->InsertNextValue(index ? "1=roof" : "8=outside");
      mesh->GetFieldData()->AddArray(labels);
    }
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), {});
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto code = view->activeMesh()->GetCellData()->GetArray("wall")->GetTuple1(0);
    view->setActivePane(1);
    for (const auto& format : {QStringLiteral("vtk"), QStringLiteral("vtp")}) {
      const auto path = directory.filePath("second." + format);
      QCOMPARE(view->activeMesh()->GetCellData()->GetArray("wall")->GetTuple1(0), code);
      QVERIFY(writeMesh(view->extensionInput(), format, path));
      auto saved = loadMeshes({path.toStdString()});
      QVERIFY(saved.ok);
      auto* mesh = saved.meshes.meshes.front().GetPointer();
      const auto labels = storedLabels(mesh, field);
      QVERIFY((labels == std::vector<Label>{{7, "atrium"}, {1, "roof"}}));
      auto* wall = vtkStringArray::SafeDownCast(mesh->GetCellData()->GetAbstractArray("wall"));
      QVERIFY(wall && wall->GetValue(0) == "roof" && wall->GetValue(1) == "roof");
      // A transform returns a new dictionary alongside already coded arrays.
      if (format == "vtk")
        view->applyResult(mesh, field, "copy");
    }
    view->setActivePane(0);
    const auto first = storedLabels(withTextArrays(view->activeMesh()), field);
    QVERIFY((first == std::vector<Label>{{7, "roof"}, {8, "outside"}}));
  }

  // A text array is a field of labels named by its strings, and a file gets text back.
  void textArraysShowAsLabels_data() {
    QTest::addColumn<QString>("format");
    QTest::newRow("legacy") << QStringLiteral("vtk");
    QTest::newRow("xml") << QStringLiteral("vtp");
  }

  void textArraysShowAsLabels() {
    QFETCH(QString, format);
    vtkNew<CountingWindow> window;
    auto load = testMeshes(1);
    auto& mesh = load.meshes.meshes.front();
    vtkNew<vtkStringArray> wall;
    wall->SetName("wall");
    for (vtkIdType i = 0; i < mesh->GetNumberOfPoints(); ++i) {
      wall->InsertNextValue(i % 3 == 0 ? "roof" : i % 3 == 1 ? "floor" : "");
    }
    mesh->GetPointData()->AddArray(wall);
    vtkNew<vtkStringArray> cells;
    cells->SetName("wall");
    vtkNew<vtkIntArray> dotted;
    dotted->SetName("wall.cell");
    for (vtkIdType i = 0; i < mesh->GetNumberOfCells(); ++i) {
      cells->InsertNextValue(i % 2 ? "roof" : "floor");
      dotted->InsertNextValue(static_cast<int>(i % 2));
    }
    mesh->GetCellData()->AddArray(cells);
    mesh->GetCellData()->AddArray(dotted);
    auto view = viewer(window, std::move(load), ViewerOptions{});
    // The dotted name must not claim the cell text's scoped dictionary.
    view->typeLabel(fieldNamed(*view, "wall.cell"), 0, "0 west");
    const size_t field = fieldNamed(*view, "wall");
    QVERIFY(field < view->renderer_.fields().size());
    const ScalarAnalysis& analysis = view->renderer_.fields()[field].analysis;
    QVERIFY(analysis.categorical && analysis.hasNaN());
    QCOMPARE(analysis.labels.size(), size_t(2));
    QVERIFY(analysis.labels[0].name == "floor" && analysis.labels[1].name == "roof");
    showOnly(*view, "wall");
    auto* legend = singleLegend(*view, "wall");
    QVERIFY(legend && legend->catEntries_.size() >= 2);
    QCOMPARE(legend->catEntries_[1].text(), QStringLiteral("1 roof"));

    QCOMPARE(view->checkLabel(field, 1, "1 floor").kind, LabelCheck::Invalid);
    view->typeLabel(field, 1, QStringLiteral("1 ceiling"));
    view->toggleBrush();
    const QPoint pos = widgetPointAt(*view, 0.33, 0.27).toPoint();
    const auto nonempty = countValue(view->labelArray(field), 0.0);
    auto* paintTool = barButton(view->brushBar_, "Paint");
    QVERIFY(paintTool);
    QTest::mouseClick(paintTool, Qt::LeftButton);
    QTest::mouseClick(view->vtkWidget_, Qt::RightButton, Qt::NoModifier, pos);
    QVERIFY(countValue(view->labelArray(field), 0.0) < nonempty);
    view->undoLabels();
    QCOMPARE(countValue(view->labelArray(field), 0.0), nonempty);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath("walls." + format);
    QVERIFY(writeMesh(view->activeMesh(), format, path));
    // The view keeps its numbers.
    QVERIFY(view->activeMesh()->GetPointData()->GetArray("wall"));
    const auto saved = loadMeshes({path.toStdString()});
    QVERIFY(saved.ok);
    vtkDataSet* file = saved.meshes.meshes.front();
    auto* text = vtkStringArray::SafeDownCast(file->GetPointData()->GetAbstractArray("wall"));
    QVERIFY(text);
    QCOMPARE(text->GetNumberOfValues(), file->GetNumberOfPoints());
    QCOMPARE(text->GetValue(0), std::string("ceiling"));
    QCOMPARE(text->GetValue(1), std::string("floor"));
    QCOMPARE(text->GetValue(2), std::string());
    auto* walls = vtkStringArray::SafeDownCast(file->GetCellData()->GetAbstractArray("wall"));
    QVERIFY(walls && walls->GetValue(0) == "floor" && walls->GetValue(1) == "roof");
    const auto ids = storedLabels(file, {"wall.cell", FieldAssociation::Cell});
    QVERIFY((ids == std::vector<Label>{{0, "west"}, {1, {}}}));
    QVERIFY(!file->GetFieldData()->GetAbstractArray("vv_text_fields"));
    // The rename changed the alphabetic order. Reopening must keep the original codes.
    codeTextArrays({file});
    const auto labels = storedLabels(file, {"wall", FieldAssociation::Point});
    QCOMPARE(labels.size(), size_t(2));
    QCOMPARE(labels.front().name, std::string("floor"));
    QCOMPARE(labels.back().name, std::string("ceiling"));
    QCOMPARE(file->GetPointData()->GetArray("wall")->GetTuple1(0), 1.0);

    // A bare 0 saves as the string "0", but reopening it must not create a name "0".
    view->typeLabel(field, 0, "0");
    QVERIFY(writeMesh(view->activeMesh(), format, path));
    auto renamed = loadMeshes({path.toStdString()});
    QVERIFY(renamed.ok);
    auto* reopened = renamed.meshes.meshes.front().GetPointer();
    codeTextArrays({reopened});
    QVERIFY(storedLabels(reopened, {"wall", FieldAssociation::Point}) == analysis.labels);
  }

  void labelsParseAndRecode() {
    QVERIFY(!parseLabel(QStringLiteral("LAA")));
    QVERIFY(!parseLabel(QString()));
    const std::optional<Label> named = parseLabel(QStringLiteral(" 2  LAA roof "));
    QVERIFY(named && named->value == 2.0 && named->name == "LAA roof");
    const std::optional<Label> bare = parseLabel(QStringLiteral("-1.5"));
    QVERIFY(bare && bare->value == -1.5 && bare->name.empty());
    QCOMPARE(labelText({2.0, "LAA"}), QStringLiteral("2 LAA"));
    QCOMPARE(labelText({2.0, {}}), QStringLiteral("2"));
    QCOMPARE(labelName({2.0, "LAA"}), QStringLiteral("LAA"));
    QCOMPARE(labelName({2.0, {}}), QStringLiteral("2"));

    vtkNew<vtkUnsignedCharArray> bytes;
    for (const int value : {1, 2, 2, 3}) {
      bytes->InsertNextValue(static_cast<unsigned char>(value));
    }
    QVERIFY(storesValue(bytes, 255.0));
    QVERIFY(!storesValue(bytes, 256.0) && !storesValue(bytes, -1.0) && !storesValue(bytes, 1.5));
    vtkNew<vtkFloatArray> floats;
    QVERIFY(storesValue(floats, 1.5) && storesValue(floats, 16777216.0));
    QVERIFY(!storesValue(floats, 16777217.0)); // 2^24 + 1 rounds in a float
    const TupleChanges changes = recode(bytes, 2.0, 7.0);
    QCOMPARE(changes.size(), size_t(2));
    QCOMPARE(countValue(bytes, 7.0), vtkIdType(2));
    restoreTuples(bytes, changes);
    QCOMPARE(countValue(bytes, 2.0), vtkIdType(2));
    QCOMPARE(countValue(bytes, 7.0), vtkIdType(0));
  }

#ifdef Q_OS_UNIX
  // A save that cannot write keeps the original file and the unsaved state. Unix only:
  // a read-only directory on Windows still takes new files.
  void failedSaveKeepsTheFile() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath("mesh.vtk");
    vtkNew<CountingWindow> window;
    auto view = openLegacy(window, path);
    QVERIFY(view);
    QFile original(path);
    QVERIFY(original.open(QIODevice::ReadOnly));
    const QByteArray bytes = original.readAll();
    original.close();
    QVERIFY(QFile::setPermissions(directory.path(), QFile::ReadOwner | QFile::ExeOwner));
    if (QFileInfo(directory.path()).isWritable()) {
      // Root writes anyway; nothing to check.
      QFile::setPermissions(directory.path(),
                            QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
      return;
    }
    paint(*view);
    view->endStroke();
    QTimer::singleShot(0, view.get(), [&]() { answerQuestion(view.get(), "Replace"); });
    const bool saved = view->saveMesh(ViewerWindow::SaveMode::InPlace);

    QFile::setPermissions(directory.path(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    QVERIFY(!saved);
    QVERIFY(view->notice_->text().startsWith("Could not write "));
    QVERIFY(view->notice_->findChild<QToolButton*>()->isVisibleTo(view->notice_));
    QVERIFY(view->isWindowModified());
    QVERIFY(original.open(QIODevice::ReadOnly));
    QCOMPARE(original.readAll(), bytes);
  }
#endif

  // The brush preview lies on the mesh; only an offset of its own beyond the mesh's keeps
  // the two from z-fighting.
  void brushPreviewDrawsOverTheMesh() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(1), ViewerOptions{});
    view->toggleBrush();

    view->updateBrushPreview(widgetPointAt(*view, 0.33, 0.27));

    QVERIFY(view->previewActor_ && view->previewActor_->GetVisibility());
    double factor = 0.0;
    double units = 0.0;
    view->previewActor_->GetMapper()->GetRelativeCoincidentTopologyPolygonOffsetParameters(factor,
                                                                                           units);
    QVERIFY(factor < 0.0 && units < 0.0);
  }

  void missingLabelArrayStopsTheBrush() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(1), {});
    showOnly(*view, "regions");
    view->toggleBrush();
    view->brushBar_->setTool(AnnotationTool::Paint);
    const QPoint pos = widgetPointAt(*view, 0.33, 0.27).toPoint();
    view->updateBrushPreview(pos);
    QVERIFY(view->previewActor_ && view->previewActor_->GetVisibility());

    view->renderer_.getPrimaryMesh()->GetPointData()->RemoveArray("regions");
    view->updateBrushPreview(pos);
    QVERIFY(!view->previewActor_->GetVisibility());
    QTest::mousePress(view->vtkWidget_, Qt::RightButton, Qt::NoModifier, pos);
    QVERIFY(!view->strokeValue_);
    QTest::mouseRelease(view->vtkWidget_, Qt::RightButton, Qt::NoModifier, pos);
    QVERIFY(!view->isWindowModified());
  }

  // The exploded view shows every field of a file as tiles, and T takes it back to one.
  void explodedViewShowsEveryField() {
    vtkNew<CountingWindow> window;
    ViewerOptions options;
    options.explode = true;
    auto view = viewer(window, testMeshes(2), options);
    const std::vector<Pane>& panes = view->renderer_.panes();
    QCOMPARE(panes.size(), size_t(2));
    QCOMPARE(panes[0].shown, panes[0].fields);
    QCOMPARE(panes[1].shown, panes[1].fields);
    QVERIFY(panes[0].fields.size() > 1);

    view->setActivePane(1);
    QVERIFY(view->explodeAction_->shortcut() == QKeySequence(Qt::Key_T));
    view->explodeAction_->trigger();
    QCOMPARE(panes[1].shown, std::vector<size_t>{panes[1].fields.front()});
    // Files whose fields are linked follow each other.
    QVERIFY(view->renderer_.fieldsLinked());
    QCOMPARE(panes[0].shown, panes[1].shown);
    view->explodeAction_->trigger();
    QCOMPARE(panes[1].shown, panes[1].fields);
    QCOMPARE(panes[0].shown, panes[0].fields);
    // The pager's last button does the same, and shows which view is on.
    QToolButton* button = nullptr;
    for (QToolButton* candidate : view->paneUi_[1].pager->findChildren<QToolButton*>()) {
      if (candidate->accessibleName() == QStringLiteral("Exploded view")) {
        button = candidate;
      }
    }
    QVERIFY(button && button->isEnabled() && button->isChecked());
    QTest::mouseClick(button, Qt::LeftButton);
    QCOMPARE(panes[1].shown, std::vector<size_t>{panes[1].fields.front()});
    QVERIFY(!button->isChecked());
    QTest::mouseClick(button, Qt::LeftButton);
    QCOMPARE(panes[1].shown, panes[1].fields);
    QVERIFY(button->isChecked());
    // From a few fields checked by hand, it shows them all.
    view->showFields(1, {panes[1].fields.back()});
    view->explode(1);
    QCOMPARE(panes[1].shown, panes[1].fields);
  }

  void linkedPaneKeepsPageForMissingField() {
    vtkNew<CountingWindow> window;
    auto view = explodedViewer(window, 2, kMaxTiles + 1);
    const Pane& pane = view->renderer_.panes().front();
    view->linkAction_->setChecked(true);
    view->showFields(1, {fieldNamed(*view, "regions")});
    QCOMPARE(pane.shown.size(), kMaxTiles);
    view->stepPane(0, 1);
    QCOMPARE(pane.shown, std::vector<size_t>{pane.fields.back()});
  }

  void annotationAddsAPageToAFullGrid() {
    vtkNew<CountingWindow> window;
    auto view = explodedViewer(window, 1, kMaxTiles);
    const Pane& pane = view->renderer_.panes().front();
    const auto first = pane.shown;
    view->toggleBrush();
    view->toggleBrush();
    QCOMPARE(pane.shown, first);
    view->stepPane(0, 1);
    QCOMPARE(pane.shown, std::vector<size_t>{fieldNamed(*view, "label")});
  }

  void explodedViewPagesAndMakesRoomForAnnotation() {
    vtkNew<CountingWindow> window;
    auto view = explodedViewer(window, 1, kMaxTiles + 1);
    const Pane& pane = view->renderer_.panes().front();
    const auto first = pane.shown;
    QCOMPARE(first.size(), kMaxTiles);
    view->stepPane(0, 1);
    QCOMPARE(pane.shown, std::vector<size_t>{pane.fields.back()});
    view->stepPane(0, -1);
    QCOMPARE(pane.shown, first);
    view->toggleBrush();
    QVERIFY(view->annotating());
    QCOMPARE(pane.shown.back(), view->selection_->field);
    QCOMPARE(pane.shown.size(), kMaxTiles);
    view->toggleBrush();
    QCOMPARE(pane.shown, first);
    view->stepPane(0, 1);
    QCOMPARE(pane.shown.size(), size_t(2));
    view->explode(0);
    QCOMPARE(pane.shown.size(), size_t(1));
  }

  void integerLabelEditsRequireLosslessValues() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(1);
    auto* mesh = load.meshes.meshes.front().GetPointer();
    vtkNew<vtkLongLongArray> ids;
    ids->SetName("ids");
    constexpr long long limit = 1LL << 53;
    for (vtkIdType i = 0; i < mesh->GetNumberOfPoints(); ++i)
      ids->InsertNextValue(i % 3 == 0 ? 1 : limit + i % 2);
    mesh->GetPointData()->AddArray(ids);
    auto view = viewer(window, std::move(load), {});
    // GetTuple1 rounds two distinct IDs to the same double, so undo cannot restore both.
    const size_t field = fieldNamed(*view, "ids");
    QVERIFY(!view->labelsEditable(field));
    QVERIFY(!storesValue(ids, static_cast<double>(limit)));
    QVERIFY(storesValue(ids, static_cast<double>(limit - 1)));
  }

  void removingSelectionSkipsInvalidFileLabels() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(1);
    auto* mesh = load.meshes.meshes.front().GetPointer();
    vtkNew<vtkUnsignedCharArray> values;
    values->SetName("zones");
    for (vtkIdType i = 0; i < mesh->GetNumberOfPoints(); ++i)
      values->InsertNextValue(static_cast<unsigned char>(1 + i % 2));
    mesh->GetPointData()->AddArray(values);
    const ScalarField zones{"zones", FieldAssociation::Point};
    storeLabels(mesh,
                zones,
                analyzeScalar(
                    {mesh}, zones.name, zones.association, {{256, {}}, {1, {}}, {2, {}}, {3, {}}}));
    auto view = viewer(window, std::move(load), {});
    showOnly(*view, "zones");
    const size_t field = fieldNamed(*view, "zones");
    view->selectLabel(field, 3);
    view->toggleBrush();
    view->removeLabel(field, 3.0);
    QVERIFY(view->annotating() && !view->painting());
    QCOMPARE(view->selection_->value, 1.0);
  }

  void annotationProtectsExistingArrays() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(1);
    vtkNew<vtkFloatArray> vector;
    vector->SetName("label");
    vector->SetNumberOfComponents(3);
    vector->SetNumberOfTuples(load.meshes.meshes.front()->GetNumberOfCells());
    vector->Fill(2.0);
    load.meshes.meshes.front()->GetCellData()->AddArray(vector);
    auto view = viewer(window, std::move(load), {});

    showOnly(*view, "voltage");
    view->brushAction_->trigger();
    QCOMPARE(view->activeMesh()->GetCellData()->GetArray("label"), vector.GetPointer());
    QVERIFY(!view->annotating() && !view->brushAction_->isChecked());
  }

  static QAbstractButton* barButton(BrushBar* bar, const QString& name) {
    for (auto* button : bar->findChildren<QAbstractButton*>())
      if (button->accessibleName() == name)
        return button;
    return nullptr;
  }

  static void clickLabel(ColorBarWidget* legend, int entry) {
    const auto layout = legend->categoryLayout();
    const auto row = entry < 0 ? layout.add : layout.entries.at(static_cast<size_t>(entry));
    QVERIFY(!row.isEmpty());
    QTest::mouseClick(legend, Qt::LeftButton, Qt::NoModifier, row.center().toPoint());
  }

  void addingLabelDoesNotStartPainting() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(1), {});
    showOnly(*view, "regions");
    auto* viewport = view->vtkWidget_;
    auto* legend = singleLegend(*view, "regions");
    QVERIFY(legend);
    auto* array = view->activeMesh()->GetPointData()->GetArray("regions");
    const int added = static_cast<int>(legend->catEntries_.size());
    clickLabel(legend, -1);
    auto* editor = legend->labelEditor_;
    QVERIFY(editor->isVisibleTo(viewport));
    QTest::keyClicks(editor, "20 scar");
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(legend->selected_, added);
    QVERIFY(!view->annotating() && !view->brushAction_->isChecked());
    QVERIFY(view->brushBar_->isHidden());
    clickLabel(legend, 7);
    QCOMPARE(view->selection_->value, 7.0);
    clickLabel(legend, added);
    QVERIFY(!view->annotating());
    view->brushAction_->trigger();
    QCOMPARE(view->selection_->value, 20.0);
    QVERIFY(view->annotating() && !view->painting());
    const QPoint pos = widgetPointAt(*view, 0.33, 0.27).toPoint();
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, pos);
    QCOMPARE(view->undo_.size(), size_t(1));
    QCOMPARE(countValue(array, 20.0), vtkIdType(0));
    QTest::keyPress(viewport, Qt::Key_A);
    QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, pos);
    // Until release the legend still marks this first stroke's label as unused.
    view->removeLabel(view->selection_->field, 20.0);
    QVERIFY(view->annotating() && view->selection_);
    QCOMPARE(view->selection_->value, 20.0);
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, pos);
    QTest::keyRelease(viewport, Qt::Key_A);
    QVERIFY(!view->painting());
    QVERIFY(countValue(array, 20.0) > 0);
    view->undoLabels();
    view->undoLabels();
    QCOMPARE(countValue(array, 20.0), vtkIdType(0));
    QVERIFY(!view->isWindowModified() && !view->painting());
    QCOMPARE(legend->catEntries_.size(), static_cast<size_t>(added));
    view->moveLabel(view->selection_->field, 7, 0);
    QTest::keyClick(viewport, Qt::Key_7);
    QCOMPARE(view->selection_->value, 7.0);
    QCOMPARE(legend->selected_, 0);
  }

  void labelDraftStaysWithItsField() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(1), {});
    showOnly(*view, "voltage");
    view->toggleBrush();
    auto* legend = view->annotationLegend();
    QVERIFY(legend);
    clickLabel(legend, -1);
    QTest::keyClicks(legend->labelEditor_, "37 draft");
    view->showFields(0, {fieldNamed(*view, "regions")});
    QVERIFY(legend->labelEditor_->isHidden());
    QVERIFY(!view->isWindowModified());
    QVERIFY(!view->annotating());
    QCOMPARE(legend->catEntries_.size(), size_t(20));
  }

  // Synthetic 64-bit point labels. Hold-to-paint must never introduce the erase value.
  void heldPaintUsesSelectedRegion() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(1);
    auto* mesh = load.meshes.meshes.front().GetPointer();
    vtkNew<vtkLongLongArray> regions;
    regions->SetName("regions");
    for (vtkIdType i = 0; i < mesh->GetNumberOfPoints(); ++i)
      regions->InsertNextValue(1 + i % 9);
    mesh->GetPointData()->AddArray(regions);
    auto view = viewer(window, std::move(load), {});
    showOnly(*view, "regions");
    view->toggleBrush();
    auto* viewport = view->vtkWidget_;
    auto* legend = singleLegend(*view, "regions");
    QVERIFY(legend && view->selection_);
    auto* array = view->labelArray(view->selection_->field);
    QVERIFY(array);
    QCOMPARE(array->GetDataType(), VTK_LONG_LONG);
    const QPoint from = widgetPointAt(*view, 0.33, 0.27).toPoint();
    const QPoint to = widgetPointAt(*view, 0.6, 0.6).toPoint();
    auto* erase = barButton(view->brushBar_, "Erase");
    QVERIFY(erase);
    QTest::mouseClick(erase, Qt::LeftButton);
    for (const auto button : {Qt::LeftButton, Qt::RightButton}) {
      const int value = button == Qt::LeftButton ? 7 : 4;
      if (button == Qt::LeftButton)
        clickLabel(legend, value - 1);
      else
        QTest::keyClick(viewport, Qt::Key_4);
      QCOMPARE(legend->selected_, value - 1);
      QCOMPARE(view->selection_->value, static_cast<double>(value));
      const auto key = button == Qt::LeftButton ? Qt::Key_A : Qt::Key_J;
      QTest::keyPress(viewport, key);
      QTest::mousePress(viewport, button, Qt::NoModifier, from);
      QTest::keyClick(viewport, Qt::Key_2);
      QCOMPARE(view->selection_->value, 2.0);
      QVERIFY(view->strokeValue_ && *view->strokeValue_ == value);
      QTest::keyRelease(viewport, key);
      QVERIFY(erase->isChecked());
      const auto painted = countValue(array, value);
      QMouseEvent move(QEvent::MouseMove,
                       QPointF(to),
                       QPointF(viewport->mapToGlobal(to)),
                       Qt::NoButton,
                       button,
                       Qt::NoModifier);
      QApplication::sendEvent(viewport, &move);
      QVERIFY(countValue(array, value) > painted);
      QTest::mouseRelease(viewport, button, Qt::NoModifier, to);
      QCOMPARE(view->undo_.size(), size_t(1));
      for (vtkIdType i = 0; i < array->GetNumberOfTuples(); ++i) {
        const auto actual = array->GetTuple1(i);
        QVERIFY(actual == value || actual == static_cast<double>(1 + i % 9));
      }
      QCOMPARE(view->renderer_.fields()[view->selection_->field].analysis.labels.size(), size_t(9));
      view->undoLabels();
      QVERIFY(!view->isWindowModified() && !view->save_->isEnabled());
      for (vtkIdType i = 0; i < array->GetNumberOfTuples(); ++i)
        QCOMPARE(array->GetTuple1(i), static_cast<double>(1 + i % 9));
    }
  }

  void annotationToolsAndShortcuts() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(1), {});
    QVERIFY(!view->save_->isEnabled());
    QVERIFY(!view->undoKey_->isEnabled());
    showOnly(*view, "voltage");
    auto* viewport = view->vtkWidget_;
    const auto before = view->renderer_.panes().front().shown;
    view->brushAction_->trigger();
    auto* array = view->activeMesh()->GetCellData()->GetArray("label");
    QVERIFY(array);
    auto* rotate = barButton(view->brushBar_, "Rotate");
    auto* erase = barButton(view->brushBar_, "Erase");
    auto* paintButton = barButton(view->brushBar_, "Paint");
    QVERIFY(rotate && erase && paintButton);
    QVERIFY(rotate->isChecked());
    QTest::keyClick(viewport, Qt::Key_9);
    QCOMPARE(view->selection_->value, 9.0);
    QTest::keyClick(viewport, Qt::Key_1);
    QCOMPARE(view->selection_->value, 1.0);
    QTest::mouseClick(rotate, Qt::LeftButton);
    const QPoint pos = widgetPointAt(*view, 0.35, 0.3).toPoint();
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, pos);
    QVERIFY(view->undo_.empty());
    QTest::keyPress(viewport, Qt::Key_A);
    QVERIFY(paintButton->isChecked());
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, pos);
    QTest::keyRelease(viewport, Qt::Key_A);
    QVERIFY(rotate->isChecked());
    const auto painted = countValue(array, 1.0);
    QVERIFY(painted > 0);
    QTest::keyPress(viewport, Qt::Key_K);
    QVERIFY(erase->isChecked());
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, pos);
    QTest::keyRelease(viewport, Qt::Key_K);
    QCOMPARE(countValue(array, 1.0), vtkIdType(0));
    view->undoLabels();
    QCOMPARE(countValue(array, 1.0), painted);
    QTest::mouseClick(paintButton, Qt::LeftButton);
    QTest::mouseClick(viewport, Qt::RightButton, Qt::NoModifier, pos);
    QCOMPARE(countValue(array, 1.0), vtkIdType(0));
    const auto target = view->selection_->field;
    const auto& shown = view->renderer_.panes().front().shown;
    view->explodeAction_->trigger();
    QCOMPARE(shown, (std::vector<size_t>{target, fieldNamed(*view, "voltage")}));
    view->explodeAction_->trigger();
    QCOMPARE(shown.size(), size_t(3));
    view->explodeAction_->trigger();
    QCOMPARE(shown, std::vector<size_t>{target});
    view->fieldsAction_->trigger();
    QVERIFY(chooseMenuRow(view.get(), "voltage"));
    QCOMPARE(shown, (std::vector<size_t>{target, fieldNamed(*view, "voltage")}));
    view->toggleBrush();
    QCOMPARE(view->renderer_.panes().front().shown, before);
  }

  void multipartAnnotationOnlyEditsFirstPart() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(2);
    load.meshes.groups = {{"multipart", {0, 1}}};
    auto view = viewer(window, std::move(load), {});
    QVERIFY(view->brushAction_->isEnabled());
    const size_t regions = fieldNamed(*view, "regions");
    const auto& scene = view->renderer_.fields()[regions];
    // The exported part can no longer infer 0, even though another part still uses it.
    view->mergeLabel(regions, 0, 1);
    auto* primary = view->renderer_.getPrimaryMesh();
    QVERIFY(storedLabels(primary, scene.field) == scene.analysis.labels);
    view->undoLabels();
    QVERIFY(storedLabels(primary, scene.field).empty());
    view->typeLabel(regions, 0, "0 roof");
    view->mergeLabel(regions, 0, 1);
    const auto& labels = view->renderer_.fields()[regions].analysis.labels;
    QVERIFY(labels.front().value == 0 && labels.front().name == "roof");
    QCOMPARE(countValue(view->labelArray(regions), 0.0), vtkIdType(0));
    QVERIFY(countValue(view->load_.meshes.meshes.back()->GetPointData()->GetArray("regions"), 0.0) >
            0);
    showOnly(*view, "voltage");
    view->toggleBrush();
    QVERIFY(view->annotating());
    QVERIFY(view->load_.meshes.meshes.front()->GetCellData()->GetArray("label"));
    QVERIFY(!view->load_.meshes.meshes.back()->GetCellData()->GetArray("label"));
    QVERIFY(view->inPlacePath().isEmpty());
  }

  // B with no labels on view adds the file's cell field "label" to it and arms its 1; B
  // again stops the brush, and once more picks the same label up.
  void brushStartsALabelField() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(1), ViewerOptions{});
    const Pane& pane = view->renderer_.panes().front();
    showOnly(*view, "voltage");
    vtkDataSet* mesh = view->renderer_.getPrimaryMesh();
    QVERIFY(!mesh->GetCellData()->GetArray("label"));

    view->brushAction_->trigger();
    QVERIFY(mesh->GetCellData()->GetArray("label"));
    const size_t label = fieldNamed(*view, "label");
    QVERIFY(label < view->renderer_.fields().size());
    QCOMPARE(pane.shown, std::vector<size_t>{label});
    QVERIFY(view->annotating() && view->selection_->field == label &&
            view->selection_->value == 1.0);
    QVERIFY(view->brushAction_->isChecked());
    QVERIFY(!view->isWindowModified());
    auto* legend = singleLegend(*view, "label");
    QVERIFY(legend);
    QVERIFY(!barButton(view->brushBar_, "Add label"));
    QVERIFY(!barButton(view->brushBar_, "Label 1"));
    QVERIFY(!legend->isHidden());
    QCOMPARE(legend->form(), LegendForm::Full);
    QCOMPARE(legend->selected_, 1);
    // 1 waits for its first cell.
    QVERIFY(legend->catEntries_[0].present && !legend->catEntries_[1].present);
    QVERIFY(view->brushBar_->isVisibleTo(view->vtkWidget_));

    paint(*view);
    view->endStroke();
    QVERIFY(legend->catEntries_[1].present);
    QVERIFY(view->isWindowModified());

    view->brushAction_->trigger();
    QVERIFY(!view->annotating() && !view->brushAction_->isChecked());
    QVERIFY(view->brushBar_->isHidden());
    view->brushAction_->trigger();
    QVERIFY(view->annotating() && view->selection_->field == label &&
            view->selection_->value == 1.0);
    // A file's own "label" of one value takes the brush too.
    vtkNew<CountingWindow> other;
    auto load = testMeshes(1);
    vtkNew<vtkIntArray> blank;
    blank->SetName("label");
    blank->SetNumberOfTuples(load.meshes.meshes.front()->GetNumberOfCells());
    blank->FillComponent(0, 0.0);
    load.meshes.meshes.front()->GetCellData()->AddArray(blank);
    auto opened = viewer(other, std::move(load), ViewerOptions{});
    showOnly(*opened, "voltage");
    opened->toggleBrush();
    QVERIFY(opened->annotating() && opened->selection_->field == fieldNamed(*opened, "label"));
    QVERIFY(opened->selection_->value == 1.0);
  }

  // The selected label paints from any tile. The other tiles
  // outline its regions, and the brush stops when its field leaves the view.
  void selectedLabelPaintsFromAnyTile() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(1), ViewerOptions{});
    const std::vector<Tile>& tiles = view->renderer_.tiles();
    const Pane& pane = view->renderer_.panes().front();
    showEveryField(*view);
    QCOMPARE(pane.shown.size(), size_t(2));
    const size_t regions = fieldNamed(*view, "regions");
    auto* array = view->renderer_.getPrimaryMesh()->GetPointData()->GetArray("regions");
    const vtkIdType threes = countValue(array, 3.0);

    // Choose a label before opening annotation.
    auto* legend = singleLegend(*view, "regions");
    QVERIFY(legend);
    emit legend->labelChosen(3);
    QVERIFY(!view->annotating());
    view->toggleBrush();
    QVERIFY(!view->painting());
    QTest::keyPress(view->vtkWidget_, Qt::Key_A);
    QVERIFY(view->annotating() && view->selection_->field == regions &&
            view->selection_->value == 3.0);
    QVERIFY(view->brushAction_->isChecked());
    QVERIFY(!view->legends_[0]->isHidden() && !view->legends_[1]->isHidden());
    QCOMPARE(legend->selected_, 3);
    auto* voltage = singleLegend(*view, "voltage");
    QVERIFY(voltage);
    QCOMPARE(voltage->selected_, -1);
    QVERIFY(view->regionBorders_ && view->regionBorders_->lines()->GetNumberOfLines() > 0);

    // The brush preview shows in every tile.
    view->updateBrushPreview(widgetPointAt(*view, 0.33, 0.27));
    QVERIFY(view->previewActor_->GetVisibility());
    QVERIFY(tiles[0].renderer->HasViewProp(view->previewActor_));
    QVERIFY(tiles[1].renderer->HasViewProp(view->previewActor_));

    // The same mesh point in the other tile takes the stroke too.
    for (const size_t tile : {size_t(0), size_t(1)}) {
      vtkRenderer* renderer = tiles[tile].renderer;
      renderer->SetWorldPoint(0.33 + 0.3 * static_cast<double>(tile), 0.27, 0.0, 1.0);
      renderer->WorldToDisplay();
      const double* display = renderer->GetDisplayPoint();
      const double scale = view->vtkWidget_->devicePixelRatioF();
      const vtkIdType before = countValue(array, 3.0);
      view->strokeValue_ = view->selection_->value;
      view->paintCells(
          view->brushCells({display[0] / scale, view->vtkWidget_->height() - display[1] / scale}));
      view->endStroke();
      QVERIFY(countValue(array, 3.0) > before);
    }
    QCOMPARE(view->undo_.size(), size_t(2));
    view->undoLabels();
    view->undoLabels();
    QCOMPARE(countValue(array, 3.0), threes);
    QVERIFY(view->undo_.empty());

    // A left drag on the mesh is a stroke, undone as one; with Shift it is the camera's.
    const QPoint from = widgetPointAt(*view, 0.33, 0.27).toPoint();
    const QPoint to = widgetPointAt(*view, 0.6, 0.6).toPoint();
    QTest::mousePress(view->vtkWidget_, Qt::LeftButton, Qt::ShiftModifier, from);
    QVERIFY(!view->strokeValue_);
    QTest::mouseRelease(view->vtkWidget_, Qt::LeftButton, Qt::ShiftModifier, from);
    QVERIFY(view->undo_.empty());
    QTest::mousePress(view->vtkWidget_, Qt::LeftButton, Qt::NoModifier, from);
    QVERIFY(view->strokeValue_);
    QTest::mouseMove(view->vtkWidget_, to);
    QTest::mouseRelease(view->vtkWidget_, Qt::LeftButton, Qt::NoModifier, to);
    QVERIFY(!view->strokeValue_);
    QCOMPARE(view->undo_.size(), size_t(1));
    QVERIFY(countValue(array, 3.0) > threes);
    QVERIFY(view->undoKey_->isEnabled());
    view->undoKey_->trigger();
    QVERIFY(!view->undoKey_->isEnabled());
    QCOMPARE(countValue(array, 3.0), threes);

    QTest::keyRelease(view->vtkWidget_, Qt::Key_A);
    emit legend->labelChosen(3);
    QVERIFY(view->annotating() && !view->painting());
    view->showFields(0, {fieldNamed(*view, "voltage")});
    QVERIFY(!view->annotating() && !view->brushAction_->isChecked());
  }

  // A shown categorical field is fixed in place, point by point: its labels are the values
  // it holds, NaN is none of them, and a label typed in is added, recoded or merged.
  void labelsEditTheShownField() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(1);
    auto& mesh = load.meshes.meshes.front();
    vtkNew<vtkFloatArray> values;
    values->SetName("sources");
    values->SetNumberOfTuples(mesh->GetNumberOfPoints());
    for (vtkIdType i = 0; i < values->GetNumberOfTuples(); ++i) {
      values->SetValue(i,
                       i % 4 == 0 ? std::numeric_limits<float>::quiet_NaN()
                                  : 100.0F + static_cast<float>(i % 3));
    }
    mesh->GetPointData()->AddArray(values);
    auto view = viewer(window, std::move(load), ViewerOptions{});
    const auto& fields = view->renderer_.panes().front().fields;
    const size_t sources = fieldNamed(*view, "sources");
    const auto field = std::find(fields.begin(), fields.end(), sources);
    QVERIFY(field != fields.end());
    showAt(*view, 0, static_cast<int>(std::distance(fields.begin(), field)));
    QVERIFY(view->labelsEditable(sources));
    QVERIFY(!view->labelsEditable(fieldNamed(*view, "voltage")));
    const auto labels = [&view, sources]() -> const std::vector<Label>& {
      return view->renderer_.fields()[sources].analysis.labels;
    };
    QCOMPARE(labels().size(), size_t(3));
    vtkDataSet* data = view->renderer_.getPrimaryMesh();
    auto* edited = data->GetPointData()->GetArray("sources");

    // B arms the first label of the field on view, not a new array.
    view->toggleBrush();
    QVERIFY(view->annotating() && view->selection_->field == sources &&
            view->selection_->value == 100.0);
    QVERIFY(!data->GetCellData()->GetArray("label"));

    // A new label needs a value of its own, is selected, and its first stroke puts it on the mesh.
    QCOMPARE(view->checkLabel(sources, -1, QStringLiteral("scar")).kind, LabelCheck::Invalid);
    QCOMPARE(view->checkLabel(sources, -1, QStringLiteral("101")).kind, LabelCheck::Invalid);
    QCOMPARE(view->checkLabel(sources, -1, QStringLiteral("103 scar")).kind, LabelCheck::Fine);
    auto* legend = singleLegend(*view, "sources");
    QVERIFY(legend);
    QTest::keyClick(view->vtkWidget_, Qt::Key_3);
    QCOMPARE(view->selection_->value, 102.0);
    QTest::mouseClick(barButton(view->brushBar_, "Paint"), Qt::LeftButton);
    QVERIFY(view->painting());
    clickLabel(legend, -1);
    auto* editor = legend->labelEditor_;
    QVERIFY(editor->isVisibleTo(view->vtkWidget_));
    QTest::keyClicks(editor, "103 scar");
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(labels().size(), size_t(4));
    QVERIFY(labels().back().value == 103.0 && labels().back().name == "scar");
    QCOMPARE(view->selection_->value, 103.0);
    QVERIFY(view->annotating() && !view->painting());
    QTest::mouseClick(view->vtkWidget_,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      widgetPointAt(*view, 0.33, 0.27).toPoint());
    QCOMPARE(view->undo_.size(), size_t(1));
    QCOMPARE(countValue(edited, 103.0), vtkIdType(0));
    QCOMPARE(legend->catEntries_.size(), size_t(5)); // and NaN's row
    QCOMPARE(legend->catEntries_[3].text(), QStringLiteral("103 scar"));
    QVERIFY(!legend->catEntries_[3].present);
    QCOMPARE(legend->selected_, 3);
    paint(*view);
    view->endStroke();
    const vtkIdType painted = countValue(edited, 103.0);
    QVERIFY(painted > 0);
    QVERIFY(legend->catEntries_[3].present);

    // A value in use merges, as one step to undo, and says so first.
    const LabelCheck merge = view->checkLabel(sources, 3, QStringLiteral("100"));
    QCOMPARE(merge.kind, LabelCheck::Merges);
    QCOMPARE(merge.hint, QStringLiteral("100 is in use. ↵ merges scar into it."));
    const vtkIdType hundreds = countValue(edited, 100.0);
    view->typeLabel(sources, 3, QStringLiteral("100"));
    QCOMPARE(labels().size(), size_t(3));
    QCOMPARE(countValue(edited, 100.0), hundreds + painted);
    QVERIFY(view->selection_->value == 100.0);
    QCOMPARE(view->notice_->text(), QStringLiteral("scar merged into 100"));
    view->undoLabels();
    QCOMPARE(countValue(edited, 103.0), painted);
    QCOMPARE(labels().size(), size_t(4));

    // A free value recodes, and an ascending list stays ascending.
    QCOMPARE(view->checkLabel(sources, 3, QStringLiteral("7 scar")).hint,
             QStringLiteral("%1 points become 7.").arg(painted));
    view->typeLabel(sources, 3, QStringLiteral("7 scar"));
    QCOMPARE(countValue(edited, 7.0), painted);
    QVERIFY(labels().front().value == 7.0 && labels().front().name == "scar");
    QTest::keyClick(view->vtkWidget_, Qt::Key_7);
    QCOMPARE(view->selection_->value, 7.0);
    QTest::keyClick(view->vtkWidget_, Qt::Key_1);
    QCOMPARE(view->selection_->value, 100.0);
    // A name alone changes no value.
    view->typeLabel(sources, 0, QStringLiteral("7 fibrosis"));
    QVERIFY(labels().front().name == "fibrosis");
    QCOMPARE(countValue(edited, 7.0), painted);

    view->undoLabels(); // the name
    view->undoLabels(); // the value
    view->undoLabels(); // the stroke
    QCOMPARE(countValue(edited, 103.0), vtkIdType(0));
    QCOMPARE(labels().size(), size_t(4));

    // A label leaves the list only when the mesh holds none of it.
    view->removeLabel(sources, 100.0);
    QCOMPARE(labels().size(), size_t(4));
    view->removeLabel(sources, 103.0);
    QCOMPARE(labels().size(), size_t(3));
    QCOMPARE(view->notice_->text(), QStringLiteral("scar removed"));

    // A row dragged to another place reorders the list and nothing on the mesh.
    emit legend->labelMoved(2, 0);
    QVERIFY(labels()[0].value == 102.0 && labels()[1].value == 100.0);
    QCOMPARE(legend->catEntries_[0].value, QStringLiteral("102"));
    QVERIFY(view->isWindowModified());
  }

  void hiddenPinVisibility() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(2);
    load.temporal = std::make_shared<TestTemporalSource>(load.meshes.meshes.front());
    auto view = viewer(window, std::move(load), ViewerOptions{});
    view->pinProbe(widgetPointAt(*view, 0.33, 0.27));
    QVERIFY(view->pin_);
    const auto pin = view->pin_;
    QAbstractButton* eye = nullptr;
    for (auto* button : view->layersPanel_->findChildren<QAbstractButton*>()) {
      if (button->accessibleName() == QStringLiteral("Show or hide mesh.vtp")) {
        eye = button;
        break;
      }
    }
    QVERIFY(eye);
    const int before = window->renders;
    eye->click();
    QCOMPARE(window->renders - before, 1);
    view->showProbe();
    QVERIFY(view->pin_);
    QVERIFY(!view->renderer_.probeAgain(*pin));
    QVERIFY(view->probeCards_.front()->isHidden());
    showAt(*view, 0, 1);
    view->showFrame(1);
    QCOMPARE(view->currentPlaybackStep_, 1);
    QVERIFY(!view->renderer_.probeAgain(*pin));
    eye->click();
    QVERIFY(view->renderer_.probeAgain(*pin));
    view->showProbe();
    QVERIFY(!view->probeCards_.front()->isHidden());
    const int beforeSolo = window->renders;
    QTest::mouseClick(eye, Qt::LeftButton, Qt::AltModifier);
    QCOMPARE(window->renders - beforeSolo, 1);
    const auto& tiles = view->renderer_.tiles();
    vtkActor* other =
        view->renderer_.context.actors[tiles[view->renderer_.panes()[1].firstTile].firstActor];
    QVERIFY(!other->GetVisibility());
    const int beforeAll = window->renders;
    QTest::mouseClick(eye, Qt::LeftButton, Qt::AltModifier);
    QCOMPARE(window->renders - beforeAll, 1);
    QVERIFY(other->GetVisibility());
  }

  void matchingProbeViews_data() {
    QTest::addColumn<bool>("split");
    QTest::newRow("files") << false;
    QTest::newRow("fields-and-files") << true;
  }

  void matchingProbeViews() {
    QFETCH(bool, split);
    auto load = testMeshes(3);
    for (const auto& mesh : load.meshes.meshes) {
      mesh->GetPointData()->RemoveArray("regions");
      vtkNew<vtkIntArray> regions;
      regions->SetName("regions");
      for (vtkIdType i = 0; i < mesh->GetNumberOfCells(); ++i) {
        regions->InsertNextValue(static_cast<int>(i % 20));
      }
      mesh->GetCellData()->AddArray(regions);
    }
    auto* reordered = vtkPolyData::SafeDownCast(load.meshes.meshes[1]);
    vtkNew<vtkCellArray> reversed;
    for (vtkIdType i = reordered->GetNumberOfCells(); i > 0; --i) {
      auto* cell = reordered->GetCell(i - 1);
      reversed->InsertNextCell(cell->GetPointIds());
    }
    reordered->SetPolys(reversed);
    auto* voltage = reordered->GetPointData()->GetArray("voltage");
    for (vtkIdType i = 0; i < voltage->GetNumberOfTuples(); ++i) {
      voltage->SetComponent(i, 0, voltage->GetComponent(i, 0) + 1000.0);
    }
    auto* shifted = vtkPolyData::SafeDownCast(load.meshes.meshes[2]);
    for (vtkIdType i = 0; i < shifted->GetNumberOfPoints(); ++i) {
      double point[3];
      shifted->GetPoint(i, point);
      shifted->GetPoints()->SetPoint(i, point[0], point[1], 1.0);
    }
    shifted->GetPoints()->Modified();
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), ViewerOptions{});
    // Every file shows voltage, or a tile for each of its two fields.
    showAt(*view, 0, 0);
    if (split) {
      showEveryField(*view);
    }
    const double scale = view->vtkWidget_->devicePixelRatioF();
    const QPointF point = widgetPointAt(*view, 0.331, 0.271);
    const int beforeHover = window->renders;
    view->requestProbe(point);
    view->showProbe();
    QCOMPARE(window->renders, beforeHover);

    const size_t expected = split ? 4 : 2;
    QCOMPARE(view->probeCards_.size(), expected);
    for (ProbeCard* card : view->probeCards_) {
      QVERIFY(!card->isHidden());
    }
    const int beforePin = window->renders;
    view->pinProbe(point);
    QCOMPARE(window->renders - beforePin, 1);
    QVERIFY(view->pin_);
    const auto matches = view->renderer_.matchingProbes(*view->pin_);
    QCOMPARE(matches.size(), expected);
    const auto source = view->renderer_.probeAgain(*view->pin_);
    QVERIFY(source);
    for (const auto& match : matches) {
      QVERIFY(match.mesh != 2);
      if (match.mesh == 1) {
        QVERIFY(match.cell != source->cell);
        if (match.field == "voltage") {
          QVERIFY(std::abs(match.value - source->value - 1000.0) < 0.01);
        }
      }
      if (match.field == "regions") {
        QVERIFY(match.category);
        QCOMPARE(match.value, static_cast<double>(match.cell % 20));
      }
    }
    // A scalar-only update reads the new values at the retained location.
    for (vtkIdType i = 0; i < voltage->GetNumberOfTuples(); ++i) {
      voltage->SetComponent(i, 0, voltage->GetComponent(i, 0) + 10.0);
    }
    const auto updated = view->renderer_.matchingProbes(*view->pin_);
    for (const auto& match : updated) {
      if (match.mesh == 1 && match.field == "voltage") {
        QVERIFY(std::abs(match.value - source->value - 1010.0) < 0.01);
      }
    }
    const int beforeVisibility = window->renders;
    QVERIFY(view->renderer_.setPartsVisible({{1, false}}));
    QCOMPARE(window->renders - beforeVisibility, 1);
    view->showProbe();
    const auto hidden = view->renderer_.matchingProbes(*view->pin_);
    QCOMPARE(hidden.size(), expected / 2);
    QVERIFY(std::none_of(
        hidden.begin(), hidden.end(), [](const auto& match) { return match.mesh == 1; }));
    QVERIFY(view->renderer_.setPartsVisible({{1, true}}));
    view->hideProbe();
    for (ProbeCard* card : view->probeCards_) {
      QVERIFY(card->isHidden());
    }
    view->showProbe();
    for (ProbeCard* card : view->probeCards_) {
      QVERIFY(!card->isHidden());
    }
    // Picking another file's categorical tile keeps that tile as the pin's source.
    if (split) {
      const auto target = std::find_if(matches.begin(), matches.end(), [](const auto& match) {
        return match.mesh == 1 && match.field == "regions";
      });
      QVERIFY(target != matches.end());
      const auto targetDisplay = view->renderer_.displayPosition(*target);
      QVERIFY(targetDisplay);
      view->pinProbe(QPointF((*targetDisplay)[0] / scale,
                             view->vtkWidget_->height() - (*targetDisplay)[1] / scale));
      QVERIFY(view->pin_);
      QCOMPARE(view->pin_->mesh, size_t(1));
      QCOMPARE(view->pin_->field, std::string("regions"));
      QCOMPARE(view->renderer_.matchingProbes(*view->pin_).size(), expected);
    }
    view->unpin();
    QVERIFY(!view->pin_);
    for (ProbeCard* card : view->probeCards_) {
      QVERIFY(card->isHidden());
    }
  }

  void unpinInteractions_data() {
    QTest::addColumn<bool>("split");
    QTest::newRow("single") << false;
    QTest::newRow("split") << true;
  }

  void unpinInteractions() {
    QFETCH(bool, split);
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(1), ViewerOptions{});
    if (split) {
      showEveryField(*view);
    }
    view->probeAction_->setChecked(true);
    const QPointF point = widgetPointAt(*view, 0.331, 0.271);
    view->pinProbe(point);
    QVERIFY(view->pin_);
    QAction* escape = nullptr;
    for (QAction* action : view->actions()) {
      if (action->shortcut() == QKeySequence(Qt::Key_Escape)) {
        escape = action;
      }
    }
    QVERIFY(escape);
    view->styleAction_->setChecked(true);
    escape->trigger();
    QVERIFY(!view->styleAction_->isChecked());
    QVERIFY(view->pin_);
    escape->trigger();
    QVERIFY(!view->pin_);
    QVERIFY(view->probeAction_->isChecked());
    view->requestProbe(point);
    view->showProbe();
    QVERIFY(!view->probeCards_.front()->isHidden());
    QVERIFY(view->probeCards_.front()->testAttribute(Qt::WA_TransparentForMouseEvents));

    view->pinProbe(point);
    QVERIFY(view->pin_);
    auto* card = view->probeCards_.back();
    auto* close = card->findChild<QToolButton*>(QStringLiteral("probeUnpin"));
    QVERIFY(close);
    QVERIFY(!close->isHidden());
    const int before = window->renders;
    QTest::mouseClick(close, Qt::LeftButton);
    QVERIFY(!view->pin_);
    QCOMPARE(window->renders - before, 1);
    QVERIFY(view->probeAction_->isChecked());
    for (ProbeCard* other : view->probeCards_) {
      QVERIFY(other->isHidden());
    }
    view->requestProbe(point);
    view->showProbe();
    QVERIFY(!view->probeCards_.front()->isHidden());
  }

  void playbackPreservesComparisonGeometry() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(2);
    load.temporal = std::make_shared<TestTemporalSource>(load.meshes.meshes.front());
    auto view = viewer(window, std::move(load), ViewerOptions{});
    // Files with the same fields are linked: the comparison follows to voltage.
    QVERIFY(view->renderer_.fieldsLinked());
    const auto& fields = view->renderer_.panes().front().fields;
    const auto field = std::find(fields.begin(), fields.end(), fieldNamed(*view, "voltage"));
    QVERIFY(field != fields.end());
    showAt(*view, 0, static_cast<int>(std::distance(fields.begin(), field)));
    QCOMPARE(legendsOf(*view, "voltage").size(), size_t(2));
    view->pinProbe(widgetPointAt(*view, 0.331, 0.271));
    QVERIFY(view->pin_);
    QCOMPARE(view->renderer_.matchingProbes(*view->pin_).size(), size_t(2));
    const double initial = view->renderer_.probeAgain(*view->pin_)->value;
    auto* comparison = view->load_.meshes.meshes[1].GetPointer();
    const auto modified = comparison->GetMTime();

    view->showFrame(1);
    view->showProbe();
    QCOMPARE(comparison->GetMTime(), modified);
    const auto matches = view->renderer_.matchingProbes(*view->pin_);
    QCOMPARE(matches.size(), size_t(2));
    QVERIFY(std::abs(matches[0].value - initial - 1.0) < 0.01);
    QVERIFY(std::abs(matches[1].value - initial) < 0.01);
  }

  void pinnedPanePresentation() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(2), ViewerOptions{});
    view->pinProbe(widgetPointAt(*view, 0.331, 0.271));
    QVERIFY(view->pin_);

    const auto visibleMarkers = [&window]() {
      int count = 0;
      auto* renderers = window->GetRenderers();
      renderers->InitTraversal();
      while (auto* tile = renderers->GetNextItem()) {
        if (!tile->GetDraw()) {
          continue;
        }
        auto* actors = tile->GetActors();
        actors->InitTraversal();
        while (auto* actor = actors->GetNextActor()) {
          if (!actor->GetPickable() && actor->GetVisibility()) {
            ++count;
          }
        }
      }
      return count;
    };
    QCOMPARE(visibleMarkers(), 2);
    // Both files step from regions to voltage, a continuous field without a swatch.
    view->stepPane(0, 1);
    QVERIFY(view->pin_);
    QTRY_COMPARE(visibleMarkers(), 2);
    QTRY_VERIFY(!view->probeCards_.front()->isHidden());
    auto* swatch = view->probeCards_.front()->findChild<QLabel*>(QStringLiteral("probeSwatch"));
    QVERIFY(swatch);
    QTRY_VERIFY(swatch->isHidden());
    view->stepPane(0, -1);
    QTRY_VERIFY(!swatch->isHidden());

    const auto matches = view->renderer_.matchingProbes(*view->pin_);
    QCOMPARE(matches.size(), size_t(2));
    QCOMPARE(matches.front().field, std::string("regions"));
    const int category = static_cast<int>(matches.front().value);
    const QColor color(Qt::magenta);
    const int before = window->renders;
    const auto regions = legendsOf(*view, "regions");
    QCOMPARE(regions.size(), size_t(2));
    emit regions.back()->categoryColorChanged(category, color);
    QCOMPARE(window->renders - before, 1);
    QTRY_VERIFY(swatch->styleSheet().contains(color.name()));
    for (auto* card : view->probeCards_) {
      auto* other = card->findChild<QLabel*>(QStringLiteral("probeSwatch"));
      QVERIFY(other);
      QVERIFY(other->styleSheet().contains(color.name()));
    }
    // The pin follows its mesh into every tile of both files and back.
    showEveryField(*view);
    QTRY_COMPARE(visibleMarkers(), 4);
    showAt(*view, 0, 0);
    QTRY_COMPARE(visibleMarkers(), 2);
  }

  // The field list's boxes add and take off tiles while it stays open, and a name shows
  // that field alone. A legend's button takes its tile off, and a legend dropped on
  // another tile trades places with it.
  void fieldListChoosesTiles() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(1), ViewerOptions{});
    const Pane& pane = view->renderer_.panes().front();
    const size_t regions = fieldNamed(*view, "regions");
    const size_t voltage = fieldNamed(*view, "voltage");
    const auto* title = view->paneUi_[0].pager->findChild<QLabel*>("scalarPagerTitle");
    QVERIFY(title);
    view->showFields(0, {regions});
    QCOMPARE(title->text(), QStringLiteral("regions"));

    // The list opens on regions; Shift+Return on voltage adds its tile.
    QVERIFY(view->fieldsAction_->shortcut() == QKeySequence(Qt::Key_F));
    view->fieldsAction_->trigger();
    QVERIFY(menuRows(view.get()));
    QWidget* keys = menuRows(view.get())->parentWidget()->focusProxy();
    QCOMPARE(menuRows(view.get())->currentItem()->text(), QStringLiteral("regions"));
    QTest::keyClick(keys, Qt::Key_Down);
    QTest::keyClick(keys, Qt::Key_Return, Qt::ShiftModifier);
    QCOMPARE(pane.shown, (std::vector<size_t>{regions, voltage}));
    QVERIFY(menuRows(view.get()));
    QCOMPARE(title->text(), QStringLiteral("2 fields of 2"));
    QVERIFY(!view->colorAction_->isEnabled());
    // Several fields are a set: Space keeps them.
    view->stepPane(0, 1);
    QCOMPARE(pane.shown.size(), size_t(2));
    // Again takes the tile off; Return shows the field alone and closes the list.
    QTest::keyClick(keys, Qt::Key_Return, Qt::ShiftModifier);
    QCOMPARE(pane.shown, std::vector<size_t>{regions});
    QTest::keyClick(keys, Qt::Key_Return);
    QCOMPARE(pane.shown, std::vector<size_t>{voltage});
    QVERIFY(!menuRows(view.get()));
    QVERIFY(view->colorAction_->isEnabled());

    // A search that leaves both offers them together.
    view->openFieldList(0);
    QTest::keyClicks(menuRows(view.get())->parentWidget()->focusProxy(), QStringLiteral("o"));
    QVERIFY(chooseMenuRow(view.get(), QStringLiteral("Show only these 2")));
    QCOMPARE(pane.shown, (std::vector<size_t>{regions, voltage}));

    // The second legend dropped on the first tile; one dropped on its own tile stays.
    const auto drop = [&view](size_t legend, size_t onTile) {
      emit view->legends_[legend]->droppedAt(
          view->vtkWidget_->mapToGlobal(view->legends_[onTile]->geometry().center()));
    };
    QVERIFY(!view->legends_[0]->isHidden() && !view->legends_[1]->isHidden());
    drop(1, 0);
    QCOMPARE(pane.shown, (std::vector<size_t>{voltage, regions}));
    drop(0, 0);
    QCOMPARE(pane.shown, (std::vector<size_t>{voltage, regions}));
    auto* remove = view->legends_[0]->findChild<QToolButton*>("legendRemove");
    QVERIFY(remove && !remove->isHidden());
    remove->click();
    QCOMPARE(pane.shown, std::vector<size_t>{regions});
    QVERIFY(remove->isHidden());
    // Space steps a lone field on, through plain geometry.
    view->stepPane(0, 1);
    QCOMPARE(pane.shown, std::vector<size_t>{voltage});
    view->stepPane(0, 1);
    QVERIFY(pane.shown.empty());
    QCOMPARE(title->text(), QStringLiteral("Geometry"));
  }

  // Two files with different fields: each pane shows its own.
  void panesShowTheirOwnFields() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(2);
    load.meshes.meshes[0]->GetPointData()->RemoveArray("regions");
    vtkNew<vtkFloatArray> dispersion;
    dispersion->SetName("dispersion");
    dispersion->DeepCopy(load.meshes.meshes[1]->GetPointData()->GetArray("voltage"));
    dispersion->SetName("dispersion");
    load.meshes.meshes[1]->GetPointData()->AddArray(dispersion);
    auto view = viewer(window, std::move(load), ViewerOptions{});
    const auto& panes = view->renderer_.panes();
    const auto title = [&view](size_t pane) {
      return view->legends_[view->renderer_.panes()[pane].firstTile]->title_;
    };

    QVERIFY(!view->renderer_.fieldsLinked());
    QVERIFY(view->linkAction_ && !view->linkAction_->isChecked());
    QCOMPARE(title(0), QStringLiteral("voltage"));
    QCOMPARE(title(1), QStringLiteral("dispersion"));
    QVERIFY(view->paneUi_[0].pager != view->paneUi_[1].pager);
    for (const auto& ui : view->paneUi_) {
      QVERIFY(ui.label && ui.pager);
      QVERIFY(view->vtkWidget_->rect().contains(ui.pager->geometry()));
    }
    QVERIFY(view->paneUi_[0].pager->geometry().right() < view->paneUi_[1].pager->geometry().left());

    // Stepping the right pane leaves the left one alone and makes the right one active.
    view->stepPane(1, 1);
    QCOMPARE(title(0), QStringLiteral("voltage"));
    QCOMPARE(title(1), QStringLiteral("regions"));
    QCOMPARE(view->activePane_, size_t(1));
    QVERIFY(view->paneUi_[1].pager->property("active").toBool());
    QVERIFY(!view->paneUi_[0].pager->property("active").toBool());
    QVERIFY(view->colorAction_->isEnabled());
    QCOMPARE(view->colorField(), std::optional<size_t>(fieldNamed(*view, "regions")));

    // A right click on the left mesh offers its fields and the link.
    const QRect left = view->paneUi_[0].label->geometry();
    QTest::mouseClick(view->vtkWidget_, Qt::RightButton, Qt::NoModifier, left.center());
    QVERIFY(menuTexts(view.get()).contains(QStringLiteral("Choose fields…")));
    QVERIFY(menuTexts(view.get()).contains(view->linkAction_->text()));
    QCOMPARE(view->activePane_, size_t(0));
    view->menu_->dismiss();

    // Every field of the right file leaves the left pane on its one.
    view->showFields(1, panes[1].fields);
    QCOMPARE(panes[1].shown.size(), size_t(3));
    QCOMPARE(panes[0].shown.size(), size_t(1));
    QCOMPARE(view->activePane_, size_t(1));
    QVERIFY(!view->colorAction_->isEnabled());
    QCOMPARE(title(0), QStringLiteral("voltage"));
    // Its tiles end above its pager; the left pane's legend stays in its pane.
    const QRect pager = view->paneUi_[1].pager->geometry();
    QVERIFY(view->paneUi_[1].label->geometry().contains(pager));
    for (size_t tile = panes[1].firstTile; tile < panes[1].firstTile + 3; ++tile) {
      QVERIFY(!view->legends_[tile]->isHidden());
      QVERIFY(view->legends_[tile]->geometry().bottom() < pager.top());
    }
    QVERIFY(left.contains(view->legends_[panes[0].firstTile]->geometry()));

    // Back on the left pane, the Color tool has its one field.
    view->setActivePane(0);
    QVERIFY(view->colorAction_->isEnabled());

    // Linked, a field both files have shows in both.
    view->linkAction_->setChecked(true);
    const auto& fields = panes[1].fields;
    const auto voltage = std::find(fields.begin(), fields.end(), fieldNamed(*view, "voltage"));
    showAt(*view, 1, static_cast<int>(std::distance(fields.begin(), voltage)));
    QCOMPARE(title(0), QStringLiteral("voltage"));
    QCOMPARE(title(1), QStringLiteral("voltage"));
  }

  void narrowPanePagersStayInsideTheirPanes() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(2), ViewerOptions{});
    view->resize(600, 480);
    view->show();
    QTRY_COMPARE(view->vtkWidget_->size(), QSize(600, 480));
    window->SetSize(600, 480);
    view->onViewportResize();

    for (const auto& ui : view->paneUi_) {
      QVERIFY(!ui.pager->isHidden());
      QVERIFY(ui.label->geometry().contains(ui.pager->geometry()));
      QVERIFY(!view->rail_->geometry().intersects(ui.pager->geometry()));
      const auto buttons =
          ui.pager->findChildren<QToolButton*>(QString(), Qt::FindDirectChildrenOnly);
      QCOMPARE(buttons.size(), 4);
      for (const auto* button : buttons) {
        QTRY_VERIFY(ui.pager->rect().contains(button->geometry()));
      }
    }
  }

  // A time series beside a static file: the bar spans the window under both panes, each
  // pane keeps its own pager, and frames bring the arrays the series' tiles show.
  void playbackBesideStaticPane() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(2);
    load.meshes.meshes[1]->GetPointData()->RemoveArray("voltage");
    load.temporal = std::make_shared<TestTemporalSource>(load.meshes.meshes.front());
    auto view = viewer(window, std::move(load), ViewerOptions{});

    QVERIFY(view->playbackBar_);
    QVERIFY(view->playbackBar_->pager()->parentWidget()->isHidden());
    for (const auto& ui : view->paneUi_) {
      QVERIFY(ui.pager && ui.pager->parentWidget() == view->vtkWidget_);
      QVERIFY(ui.pager->geometry().bottom() < view->playbackBar_->geometry().top());
    }
    QCOMPARE(view->streamed_, std::vector<std::string>{"regions"});
    showAt(*view, 0, 1);
    QCOMPARE(view->streamed_, std::vector<std::string>{"voltage"});
    QVERIFY(view->renderer_.context.actors.front()->GetMapper()->GetScalarVisibility());
    // The series' range covers its sampled frames; the static file's field keeps its own.
    QCOMPARE(view->renderer_.fields()[fieldNamed(*view, "voltage")].globalRange[1], 962.0);
    view->showFields(0, view->renderer_.panes()[0].fields);
    QCOMPARE(view->streamed_, (std::vector<std::string>{"regions", "voltage"}));
    view->stepPane(1, 1);
    QCOMPARE(view->streamed_, (std::vector<std::string>{"regions", "voltage"}));

    // A pin on the series traces the field of its tile.
    showAt(*view, 0, 0);
    view->pinProbe(widgetPointAt(*view, 0.331, 0.271));
    QVERIFY(view->pin_);
    QCOMPARE(view->traced_, std::optional<size_t>(fieldNamed(*view, "regions")));
    showAt(*view, 0, 1);
    QCOMPARE(view->traced_, std::optional<size_t>(fieldNamed(*view, "voltage")));
    showAt(*view, 0, -1);
    QVERIFY(!view->traced_);
  }

  void playbackRangeIncludesStaticData() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(2);
    auto* values = load.meshes.meshes[1]->GetPointData()->GetArray("voltage");
    values->SetTuple1(0, -5.0);
    values->Modified();
    load.temporal = std::make_shared<TestTemporalSource>(load.meshes.meshes.front());
    auto view = viewer(window, std::move(load), ViewerOptions{});
    showAt(*view, 0, 1);

    const auto& field = view->renderer_.fields()[fieldNamed(*view, "voltage")];
    QCOMPARE(field.globalRange[0], -5.0);
    QCOMPARE(field.globalRange[1], 962.0);
  }

  void vtkhdfFieldSwitchAtCurrentStep() {
#if __has_include(<vtkHDFWriter.h>)
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = QFile::encodeName(dir.filePath(QStringLiteral("stimulation.vtkhdf")));
    vtkNew<TemporalTestMesh> data;
    vtkNew<vtkHDFWriter> writer;
    writer->SetFileName(path.constData());
    writer->SetInputConnection(data->GetOutputPort());
    writer->SetWriteAllTimeSteps(true);
    QVERIFY(writer->Write());
    auto load = loadMeshes({path.toStdString()});
    QVERIFY(load.ok);
    QVERIFY(load.temporal && load.temporal->playable());
    vtkNew<CountingWindow> window;
    auto view = viewer(window, std::move(load), ViewerOptions{});
    view->showFrame(1);

    for (const int position : {1, 0, 1}) {
      showAt(*view, 0, position);
      auto* mapper = view->renderer_.context.actors.front()->GetMapper();
      QVERIFY(mapper->GetScalarVisibility());
      const char* name = position == 1 ? "voltage" : "regions";
      QCOMPARE(QString::fromUtf8(mapper->GetArrayName()), QString::fromLatin1(name));
      auto* values = view->load_.meshes.meshes.front()->GetPointData()->GetArray(name);
      QVERIFY(values);
      QCOMPARE(values->GetTuple1(0), position == 1 ? 100.0 : 0.0);
    }
    const auto& field = view->renderer_.fields()[fieldNamed(*view, "voltage")];
    QCOMPARE(field.globalRange[1], 1060.0);
#else
    QSKIP("The installed VTK has no VTKHDF writer.");
#endif
  }

  void colorPanelTypedValuesKeepPrecision() {
    vtkNew<CountingWindow> window;
    ViewerOptions options;
    options.fixedRange = std::array<double, 2>{0.003, 999.875};
    auto load = testMeshes(1);
    load.meshes.meshes.front()->GetPointData()->RemoveArray("regions");
    auto view = viewer(window, std::move(load), options);
    view->updateColorRange();
    ColorBarWidget* legend = view->legends_.front();
    auto* min = view->colorPanel_->findChild<QLineEdit*>(QStringLiteral("colorPanelMin"));
    auto* max = view->colorPanel_->findChild<QLineEdit*>(QStringLiteral("colorPanelMax"));
    QVERIFY(min && max);
    const auto enter = [](QLineEdit* edit, const QString& text) {
      edit->selectAll();
      QTest::keyClicks(edit, text);
      QTest::keyClick(edit, Qt::Key_Return);
    };

    enter(min, QStringLiteral("12.2500"));
    enter(max, QStringLiteral("999.87500"));
    view->updateColorRange();

    QCOMPARE(legend->clipMin_, 12.25);
    QCOMPARE(legend->valueText(legend->clipMin_), QStringLiteral("12.25"));
    QCOMPARE(legend->valueText(legend->clipMax_), QStringLiteral("999.875"));

    const auto buttons = view->colorPanel_->findChildren<QToolButton*>();
    const auto reset = std::find_if(buttons.cbegin(), buttons.cend(), [](const auto* button) {
      return button->text() == QStringLiteral("Use data range");
    });
    QVERIFY(reset != buttons.cend());
    (*reset)->click();

    QCOMPARE(legend->clipMin_, 0.003);
    QCOMPARE(legend->valueText(legend->clipMin_), QStringLiteral("0.003"));
    QCOMPARE(legend->valueText(legend->clipMax_), QStringLiteral("1000"));

    const int initialWidth = legend->width();
    enter(min, QStringLiteral("0.12345678901234567"));
    enter(max, QStringLiteral("876.5432109876543"));
    QVERIFY(legend->width() > initialWidth);
    QCOMPARE(legend->size(), legend->sizeHint());
    QVERIFY(view->vtkWidget_->rect().contains(legend->geometry()));
    for (const QRectF& value : legend->clipValueRects()) {
      QVERIFY(!value.isEmpty());
      QVERIFY(QRectF(legend->rect()).contains(value));
    }

    enter(max, QStringLiteral("99999"));
    QCOMPARE(legend->valueText(legend->clipMax_), QStringLiteral("1000"));
    QCOMPARE(legend->width(), initialWidth);
  }

  void categoricalNaNColors_data() {
    QTest::addColumn<bool>("split");
    QTest::addColumn<bool>("cells");
    for (const bool split : {false, true}) {
      for (const bool cells : {false, true}) {
        const auto name = QStringLiteral("%1-%2").arg(split).arg(cells);
        QTest::newRow(qPrintable(name)) << split << cells;
      }
    }
  }

  void categoricalNaNColors() {
    QFETCH(bool, split);
    QFETCH(bool, cells);
    vtkNew<CountingWindow> window;
    auto load = testMeshes(2, 3);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (size_t i = 0; i < load.meshes.meshes.size(); ++i) {
      auto* mesh = load.meshes.meshes[i].Get();
      mesh->GetPointData()->Initialize();
      auto* attributes = cells ? static_cast<vtkDataSetAttributes*>(mesh->GetCellData())
                               : static_cast<vtkDataSetAttributes*>(mesh->GetPointData());
      const auto count = cells ? mesh->GetNumberOfCells() : mesh->GetNumberOfPoints();
      for (const char* name : {"af_sources", "finite"}) {
        vtkNew<vtkFloatArray> field;
        field->SetName(name);
        for (vtkIdType j = 0; j < count; ++j) {
          field->InsertNextValue(static_cast<float>(j % 2));
        }
        if (i == 1 && std::string_view(name) == "af_sources") {
          field->SetComponent(count - 1, 0, nan);
        }
        attributes->AddArray(field);
      }
    }
    auto view = viewer(window, std::move(load), ViewerOptions{});
    if (split) {
      showEveryField(*view);
    }
    // Both files show af_sources, beside a tile for finite when split.
    const std::vector<ColorBarWidget*> bars = legendsOf(*view, "af_sources");
    QCOMPARE(bars.size(), size_t(2));
    QVERIFY(view->renderer_.fields()[fieldNamed(*view, "af_sources")].analysis.hasNaN());
    QVERIFY(!view->renderer_.fields()[fieldNamed(*view, "finite")].analysis.hasNaN());
    const std::vector<ColorBarWidget*> finite = legendsOf(*view, "finite");
    QCOMPARE(finite.size(), split ? size_t(2) : size_t(0));
    for (auto* bar : finite) {
      QCOMPARE(bar->catEntries_.size(), size_t(2));
    }
    for (auto* bar : bars) {
      QVERIFY(bar);
      QCOMPARE(bar->catEntries_.size(), size_t(3));
      QCOMPARE(bar->catEntries_.back().text(), QStringLiteral("NaN / No value"));
      QVERIFY(bar->subtitle_.contains(QStringLiteral("2 categories")));
    }
    const auto original = bars.front()->catEntries_;

    int before = window->renders;
    emit bars.front()->categoryColorChanged(2, QColor(Qt::magenta));
    QCOMPARE(window->renders - before, 1);
    for (auto* bar : bars) {
      QCOMPARE(bar->catEntries_[0].color, original[0].color);
      QCOMPARE(bar->catEntries_[1].color, original[1].color);
      QCOMPARE(bar->catEntries_[2].color, QColor(Qt::magenta));
    }
    if (!split) {
      QAbstractButton* missing = nullptr;
      for (auto* button : view->colorPanel_->findChildren<QAbstractButton*>()) {
        if (button->accessibleName() == QStringLiteral("Color of NaN / No value")) {
          missing = button;
          break;
        }
      }
      QVERIFY(missing);
      QCOMPARE(missing->accessibleName(), QStringLiteral("Color of NaN / No value"));
      showAt(*view, 0, 1);
      QCOMPARE(bars.front()->catEntries_.size(), size_t(2));
      showAt(*view, 0, 0);
      QCOMPARE(bars.front()->catEntries_.back().color, QColor(Qt::magenta));
      before = window->renders;
      emit view->colorPanel_->categoryColorChanged(2, QColor(Qt::cyan));
      QCOMPARE(window->renders - before, 1);
      QCOMPARE(bars.front()->catEntries_.back().color, QColor(Qt::cyan));
    }
    emit bars.front()->paletteChosen(QStringLiteral("okabe-ito"));
    const auto expected = split ? QColor(Qt::magenta) : QColor(Qt::cyan);
    for (auto* bar : bars) {
      QCOMPARE(bar->catEntries_.back().color, expected);
    }

    emit bars.front()->categoryColorChanged(2, std::nullopt);
    for (auto* bar : bars) {
      QCOMPARE(bar->catEntries_.back().color, original.back().color);
    }
  }

  // A field's range and colors change in every pane that shows it.
  void sharedFieldUpdates() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(3);
    for (auto& mesh : load.meshes.meshes) {
      auto* values = vtkFloatArray::SafeDownCast(mesh->GetPointData()->GetArray("voltage"));
      QVERIFY(values);
      values->SetValue(0, 0.006F);
      values->Modified();
    }
    auto view = viewer(window, std::move(load), ViewerOptions{});
    showEveryField(*view);
    const std::vector<ColorBarWidget*> voltage = legendsOf(*view, "voltage");
    const std::vector<ColorBarWidget*> regions = legendsOf(*view, "regions");
    QCOMPARE(voltage.size(), size_t(3));
    QCOMPARE(regions.size(), size_t(3));
    ColorBarWidget* bar = voltage.front();
    int before = window->renders;
    emit bar->clipRangeChanged(100.0, 500.0);
    QCOMPARE(window->renders - before, 1);
    const SceneField& field = view->renderer_.fields()[fieldNamed(*view, "voltage")];
    QCOMPARE(field.clipRange[0], 100.0);
    QCOMPARE(field.clipRange[1], 500.0);
    for (auto* legend : voltage) {
      QCOMPARE(legend->clipMin_, 100.0);
    }
    const auto windowFlags = bar->windowFlags();
    // Give the legend its own surface while the VTK parent stays offscreen.
    bar->setWindowFlags(Qt::Window);
    bar->show();
    QVERIFY(QTest::qWaitForWindowExposed(bar));
    const auto enter = [bar](size_t index, const QString& input) {
      const QPoint text = bar->clipValueRects()[index].center().toPoint();
      QTest::mouseDClick(bar, Qt::LeftButton, Qt::NoModifier, text);
      QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, text);
      auto* editor = bar->findChild<QLineEdit*>();
      if (!editor || !editor->isVisible())
        return false;
      QTest::keyClicks(editor, input);
      // Not keyClick: its QPointer guard trips a clang-analyzer 18 false use-after-free.
      // The editor outlives Return, so press and release are equivalent here.
      QTest::keyPress(editor, Qt::Key_Return);
      QTest::keyRelease(editor, Qt::Key_Return);
      return true;
    };
    QVERIFY(enter(0, QStringLiteral("100.1234567890123")));
    QVERIFY(enter(1, QStringLiteral("500.1234567890123")));

    for (auto* legend : voltage) {
      QCOMPARE(legend->valueText(legend->clipMin_), QStringLiteral("100.1234567890123"));
      QCOMPARE(legend->valueText(legend->clipMax_), QStringLiteral("500.1234567890123"));
      QCOMPARE(legend->width(), legend->sizeHint().width());
      for (const QRectF& value : legend->clipValueRects()) {
        QVERIFY(!value.isEmpty());
        QVERIFY(QRectF(legend->rect()).contains(value));
      }
    }
    QVERIFY(enter(0, QStringLiteral("0.004")));
    bar->setWindowFlags(windowFlags);
    view->layoutPanes();
    before = window->renders;
    emit bar->colormapChosen(QStringLiteral("viridis"), true);
    QCOMPARE(window->renders - before, 1);
    for (auto* legend : voltage) {
      QCOMPARE(legend->clipMin_, static_cast<double>(0.006F));
      QCOMPARE(legend->valueText(legend->clipMin_), QStringLiteral("0.006"));
      QCOMPARE(legend->valueText(legend->clipMax_), QStringLiteral("500.1234567890123"));
    }
    before = window->renders;
    emit regions.front()->paletteChosen(QStringLiteral("okabe-ito"));
    QCOMPARE(window->renders - before, 1);
    QCOMPARE(view->renderer_.fields()[fieldNamed(*view, "regions")].analysis.coloring.palette,
             findCategoryPalette("okabe-ito"));
    before = window->renders;
    emit regions.front()->categoryColorChanged(19, QColor(Qt::magenta));
    QCOMPARE(window->renders - before, 1);
    for (auto* legend : regions) {
      QCOMPARE(legend->catEntries_[19].color, QColor(Qt::magenta));
    }
    QVERIFY(!view->renderer_.setPartsVisible({{0, false}, {999, false}}));
    QVERIFY(view->renderer_.context.actors.front()->GetVisibility());
  }

  // A file without a field has no tile for it, and is not linked to the one that has.
  void fileWithoutAField() {
    vtkNew<CountingWindow> window;
    auto load = testMeshes(2);
    load.meshes.meshes.front()->GetPointData()->RemoveArray("voltage");
    auto view = viewer(window, std::move(load), ViewerOptions{});
    showEveryField(*view);
    const size_t voltage = fieldNamed(*view, "voltage");
    const auto& panes = view->renderer_.panes();
    QCOMPARE(panes[0].fields.size(), size_t(1));
    QCOMPARE(panes[1].fields.size(), size_t(2));
    QVERIFY(!view->renderer_.fieldsLinked());
    const std::vector<ColorBarWidget*> legends = legendsOf(*view, "voltage");
    QCOMPARE(legends.size(), size_t(1));
    const int before = window->renders;
    emit legends.front()->colormapChosen(QStringLiteral("hue wheel"), false);
    QCOMPARE(window->renders - before, 1);
    QCOMPARE(view->renderer_.fields()[voltage].analysis.colormap.map, findColormap("hue wheel"));
    QVERIFY(legends.front()->subtitle_.contains(QStringLiteral("cyclic")));
  }

  void overflowCategoryEditing() {
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(2), ViewerOptions{});
    showEveryField(*view);
    const std::vector<ColorBarWidget*> regions = legendsOf(*view, "regions");
    QCOMPARE(regions.size(), size_t(2));
    ColorBarWidget* bar = regions.front();
    bar->resize(bar->fitPanel(QSize(280, 200), 8));
    const auto layout = bar->categoryLayout();
    QVERIFY(layout.hidden > 0);
    const int entry = static_cast<int>(layout.entries.size()) - 1;
    QVERIFY(layout.entries.back().isEmpty());
    QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, layout.more.center().toPoint());
    QVERIFY(chooseMenuRow(bar, bar->catEntries_[static_cast<size_t>(entry)].text()));
    QVERIFY(menuRows(bar));
    for (auto* swatch : view->menu_->findChildren<QToolButton*>()) {
      if (swatch->toolTip() == QStringLiteral("#ff00ff")) {
        swatch->click();
      }
    }
    QCOMPARE(bar->catEntries_[static_cast<size_t>(entry)].color, QColor(Qt::magenta));
    QCOMPARE(regions.back()->catEntries_[static_cast<size_t>(entry)].color, QColor(Qt::magenta));
    const auto voltage = legendsOf(*view, "voltage");
    QCOMPARE(voltage.size(), size_t(2));
    QVERIFY(voltage.front()->catEntries_.empty());
  }
  void benchmarkSplitSetup_data() {
    QTest::addColumn<int>("files");
    QTest::addColumn<int>("side");
    QTest::newRow("one-file-16k-points") << 1 << 128;
    QTest::newRow("four-files-16k-points") << 4 << 128;
    QTest::newRow("eight-files-16k-points") << 8 << 128;
    QTest::newRow("four-files-263k-points") << 4 << 512;
  }

  void benchmarkSplitSetup() {
    if (qEnvironmentVariableIntValue("VV_RUN_BENCHMARKS") != 1) {
      QTest::qSkip("Set VV_RUN_BENCHMARKS=1 to run performance measurements.", __FILE__, __LINE__);
      return;
    }
    QFETCH(int, files);
    QFETCH(int, side);
    vtkNew<CountingWindow> window;
    window->SetSize(1200, 800);
    const auto load = testMeshes(files, side);
    QBENCHMARK {
      // Each opened file starts without cached VTK scalar ranges.
      for (const auto& mesh : load.meshes.meshes) {
        auto* data = mesh->GetPointData();
        for (int i = 0; i < data->GetNumberOfArrays(); ++i) {
          data->GetArray(i)->Modified();
        }
      }
      ViewerWindow view(load, ViewerOptions{}, window, nullptr);
      showEveryField(view);
    }
  }

  void benchmarkSharedFieldInteraction() {
    if (qEnvironmentVariableIntValue("VV_RUN_BENCHMARKS") != 1) {
      QTest::qSkip("Set VV_RUN_BENCHMARKS=1 to run performance measurements.", __FILE__, __LINE__);
      return;
    }
    vtkNew<CountingWindow> window;
    auto view = viewer(window, testMeshes(8), ViewerOptions{});
    showEveryField(*view);
    const auto legends = legendsOf(*view, "voltage");
    QCOMPARE(legends.size(), size_t(8));
    ColorBarWidget* legend = legends.front();
    int step = 0;
    QBENCHMARK {
      const double lower = 100.0 + (step++ % 100);
      emit legend->clipRangeChanged(lower, lower + 500.0);
      QApplication::processEvents();
    }
  }
};

int main(int argc, char* argv[]) {
  // The management dialog runs the extension subcommand of the same executable.
  if (argc > 1 && QByteArray(argv[1]) == "extension")
    return runExtensionCommand(argc, argv);
  if (argc == 5 && QByteArray(argv[1]) == "transform") {
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args[2] == "fail") {
      std::fputs("Transform error\n", stderr);
      return 1;
    }
    return QFile::copy(args[3], args[4]) ? 0 : 1;
  }
  QApplication app(argc, argv);
  app.setAttribute(Qt::AA_Use96Dpi);
  ViewerTests tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "ViewerTests.moc"
