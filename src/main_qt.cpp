#include "Extensions.h"
#include "MeshLoading.h"
#include "SelfUpdate.h"
#include "TemporalSource.h"
#include "ViewerWindow.h"
#include "version.h"

#include <QApplication>
#include <QCoreApplication>
#include <QCursor>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QScreen>
#include <QString>
#include <QStyle>
#include <QSurfaceFormat>
#include <QVTKOpenGLNativeWidget.h>
#ifdef _WIN32
#include <windows.h>
#endif
#include <array>
#include <cmath>
#include <cstdlib>
#include <cxxopts.hpp>
#include <iostream>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <vector>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace {

struct Args {
  std::vector<std::string> meshfiles;
  bool split = false;
  bool overlay = false;
  bool common_cat_lut = false;
  bool annotate = false;
  std::optional<std::array<double, 2>> range;
  bool version = false;
  bool help = false;
};

// Accepts exactly "min,max" with finite min < max; the classic locale keeps the
// decimal separator independent of the user's environment.
std::optional<std::array<double, 2>> parseRange(const std::string& text) {
  std::istringstream input(text);
  input.imbue(std::locale::classic());
  std::array<double, 2> range{};
  char delimiter = '\0';
  if (!(input >> range[0] >> delimiter >> range[1]) || delimiter != ',' ||
      !std::isfinite(range[0]) || !std::isfinite(range[1]) || range[0] >= range[1]) {
    return std::nullopt;
  }
  // Skipping trailing whitespace may set failbit once eof is reached; only eof matters.
  input >> std::ws;
  if (!input.eof()) {
    return std::nullopt;
  }
  return range;
}

Args parseArgs(int argc, char* argv[]) {
  Args args;
  std::string range;
  cxxopts::Options options("vv", "A Qt-based mesh viewer");
  options.positional_help(
      "<meshfile> [<meshfile2> ...] | update | extension <build|install|list|remove|run>");
  options.add_options()(
      "s,split",
      "Open every file split into a tile per scalar instead of one scalar at a time",
      cxxopts::value<bool>(args.split))(
      "e,explode", "Same as --split", cxxopts::value<bool>(args.split))(
      "o,overlay",
      "Show all files together in one view instead of side by side",
      cxxopts::value<bool>(args.overlay))(
      "C,common-cat-lut",
      "Share one categorical colormap across all categorical scalars for cross-scalar comparison",
      cxxopts::value<bool>(args.common_cat_lut))(
      "a,annotate",
      "Start in annotation mode, painting a per-cell 'label' array (B toggles it)",
      cxxopts::value<bool>(args.annotate))(
      "r,range",
      "Pin the color range for continuous scalars, e.g. -80,40",
      cxxopts::value<std::string>(range))(
      "v,version", "Show version and exit", cxxopts::value<bool>(args.version))(
      "h,help", "Show help and exit", cxxopts::value<bool>(args.help))(
      "meshfiles",
      "Mesh files (several open side by side) or '-'",
      cxxopts::value<std::vector<std::string>>(args.meshfiles));
  options.parse_positional({"meshfiles"});

  bool hasRange = false;
  try {
    hasRange = options.parse(argc, argv).count("range") != 0;
    // cxxopts exceptions all derive from std::exception; catching the base type
    // works across cxxopts versions (older ones lack the cxxopts::exceptions
    // namespace) and keeps the Ubuntu/Docker system-cxxopts build green.
  } catch (const std::exception& e) {
    std::cerr << "vv: " << e.what() << "\n\n" << options.help() << '\n';
    std::exit(1);
  }

  if (args.help) {
    std::cout << options.help() << '\n';
    std::exit(0);
  }
  if (args.version) {
    std::cout << "vv version " << VV_VERSION << " (built " << VV_BUILD_DATE << ")\n";
    std::exit(0);
  }
  if (args.meshfiles.empty()) {
    std::cerr << "Usage: vv <meshfile> [<meshfile2> ...]\n" << options.help() << '\n';
    std::exit(1);
  }
  if (hasRange) {
    args.range = parseRange(range);
    if (!args.range) {
      std::cerr << "vv: --range expects finite min,max with min < max (e.g. -80,40)\n";
      std::exit(1);
    }
  }
  return args;
}

QString binaryPath() {
#ifdef __APPLE__
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::vector<char> path(size);
  if (_NSGetExecutablePath(path.data(), &size) != 0)
    return {};
  return QFileInfo(QString::fromUtf8(path.data())).canonicalFilePath();
#elif defined(_WIN32)
  wchar_t path[MAX_PATH];
  const DWORD size = GetModuleFileNameW(nullptr, path, MAX_PATH);
  return size && size < MAX_PATH ? QDir::fromNativeSeparators(QString::fromWCharArray(path))
                                 : QString();
#else
  return QFileInfo("/proc/self/exe").canonicalFilePath();
#endif
}

} // namespace

int main(int argc, char* argv[]) try {
  if (argc >= 2 && std::string(argv[1]) == "extension")
    return runExtensionCommand(argc, argv);

  // Apply before parsing options or consuming a mesh from stdin. Keep all three
  // streams attached to the new process so pipes and exit codes still work.
  const QString binary = binaryPath();
  const auto package = Package::current(binary);
  QProcess next;
  bool restarted = false;
  const auto failure = package.apply([&]() {
    QStringList args;
    for (int i = 1; i < argc; ++i)
      args << QString::fromLocal8Bit(argv[i]);
    next.setProcessChannelMode(QProcess::ForwardedChannels);
    next.setInputChannelMode(QProcess::ForwardedInputChannel);
    next.start(package.executable, args);
    restarted = next.waitForStarted();
    return restarted;
  });
  if (restarted) {
    next.waitForFinished(-1);
    return next.exitCode();
  }
  if (!failure.isEmpty())
    std::cerr << "vv: " << failure.toStdString() << '\n';
  // A mesh file named "update" can still be opened as ./update.
  if (argc >= 2 && std::string(argv[1]) == "update") {
    return runSelfUpdate(argc, argv, package);
  }
  Args args = parseArgs(argc, argv);

  MeshLoadResult loadResult = loadMeshes(args.meshfiles, readExtensionMesh);
  if (!loadResult.ok) {
    std::cerr << loadResult.error << '\n';
    return loadResult.exitCode;
  }
  // The slice views share one 3-D view, which shows every file.
  if (args.overlay || !loadResult.volumes.empty()) {
    overlayGroups(loadResult.meshes);
  }

  QSurfaceFormat format = QVTKOpenGLNativeWidget::defaultFormat();
  format.setSwapInterval(0);
  format.setSamples(0);
  QSurfaceFormat::setDefaultFormat(format);
#ifdef _WIN32
  QCoreApplication::addLibraryPath(QFileInfo(binary).dir().filePath("plugins"));
#elif defined(__APPLE__)
  QCoreApplication::addLibraryPath(QFileInfo(binary).dir().absoluteFilePath("../PlugIns"));
#endif

  QApplication app(argc, argv);

  ViewerOptions viewerOptions;
  viewerOptions.fixedRange = args.range;
  viewerOptions.mode = args.split ? PaneMode::Split : PaneMode::Single;
  viewerOptions.commonCatLut = args.common_cat_lut;
  const bool singleFile = args.meshfiles.size() == 1;
  const bool timeSeries = loadResult.temporal && loadResult.temporal->playable();
  viewerOptions.annotate = args.annotate && singleFile && !timeSeries;
  if (args.annotate && !singleFile) {
    std::cerr << "Warning: --annotate needs a single mesh file; ignoring --annotate.\n";
  } else if (args.annotate && timeSeries) {
    std::cerr << "Warning: --annotate is not supported for a time series; ignoring --annotate.\n";
  }

  ViewerWindow window(std::move(loadResult), viewerOptions);
  // Maximize on the screen under the cursor; the window manager would otherwise
  // pick the primary screen. The centered size is what un-maximizing restores.
  if (QScreen* screen = QGuiApplication::screenAt(QCursor::pos())) {
    const QRect available = screen->availableGeometry();
    window.setGeometry(QStyle::alignedRect(
        Qt::LeftToRight, Qt::AlignCenter, window.size().boundedTo(available.size()), available));
  }
  setupExtensions(window);
  window.showMaximized();
  setupUpdates(window, window.updateButton(), package, failure);
  return QApplication::exec();
} catch (const std::exception& e) {
  std::cerr << "vv: fatal: " << e.what() << '\n';
  return 1;
}
