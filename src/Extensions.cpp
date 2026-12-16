#include "Extensions.h"

#include "ExtensionMenu.h"
#include "Notice.h"
#include "Question.h"
#include "ViewerWindow.h"

#include <QAction>
#include <QActionGroup>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtkDataArray.h>
#include <vtkDataSetAttributes.h>

namespace {

constexpr int kRunTimeoutMs = 900000;
constexpr auto kManifest = "vv-extension.json";
constexpr auto kUsage =
    "Usage: vv extension install [DIRECTORY]\n"
    "       vv extension install REPOSITORY [SUBDIRECTORY]\n"
    "       vv extension build [claude|codex|pi]\n"
    "       vv extension list\n"
    "       vv extension remove NAME\n"
    "       vv extension run [--overwrite-scalar] NAME|./DIRECTORY INPUT OUTPUT.vtk\n"
    "       By default, duplicate scalar names get a suffix such as -2.";

struct Extension {
  QString name;
  QString directory;
  QStringList command;
  QStringList reads;
  ScalarField scalar{};
};

QDir extensionDir() {
  const auto path = qEnvironmentVariable("VV_EXTENSION_DIR");
  return QDir(path.isEmpty()
                  ? QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
                        "/vv/extensions"
                  : path);
}

std::optional<Extension> readExtension(const QDir& dir) {
  const QFileInfo manifestFile(dir.filePath(kManifest));
  QFile file(manifestFile.filePath());
  if (manifestFile.isSymLink() || !manifestFile.isFile() || !file.open(QIODevice::ReadOnly) ||
      file.size() > 65536)
    return std::nullopt;
  const auto manifest = QJsonDocument::fromJson(file.read(65536)).object();
  Extension extension{manifest.value("name").toString(), dir.absolutePath(), {}, {}};
  if (!QRegularExpression("\\A[a-z][a-z0-9_-]{0,47}\\z").match(extension.name).hasMatch())
    return std::nullopt;
  const auto arguments = manifest.value("command").toArray();
  for (const auto arg : arguments) {
    if (!arg.isString() || arg.toString().contains(QChar::Null))
      return std::nullopt;
    extension.command << arg.toString();
  }
  if (extension.command.value(0).isEmpty())
    return std::nullopt;
  const bool cell = manifest.contains("cellScalar");
  if (cell || manifest.contains("pointScalar")) {
    const auto name = manifest.value(cell ? "cellScalar" : "pointScalar").toString();
    if (manifest.contains("reads") || (cell && manifest.contains("pointScalar")) ||
        !QRegularExpression("\\A[a-zA-Z0-9_][a-zA-Z0-9_.-]*\\z").match(name).hasMatch())
      return std::nullopt;
    extension.scalar = {name.toStdString(),
                        cell ? FieldAssociation::Cell : FieldAssociation::Point};
  }
  if (manifest.contains("reads")) {
    const auto suffixes = manifest.value("reads").toArray();
    if (suffixes.isEmpty())
      return std::nullopt;
    for (const auto suffix : suffixes) {
      const auto value = suffix.toString().toLower();
      if (!QRegularExpression("\\A\\.[a-z0-9][a-z0-9._+-]*\\z").match(value).hasMatch())
        return std::nullopt;
      extension.reads << value;
    }
  }
  return extension;
}

std::vector<Extension> installed() {
  const auto root = extensionDir();
  std::vector<Extension> extensions;
  const auto dirs = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
  for (const auto& name : dirs) {
    auto extension = readExtension(root.filePath(name));
    if (extension && extension->name == name)
      extensions.push_back(std::move(*extension));
  }
  return extensions;
}

QString cloneRepository(const QString& repository, const QString& destination) {
  QProcess git;
  git.setProcessChannelMode(QProcess::ForwardedChannels);
  auto env = QProcessEnvironment::systemEnvironment();
  if (!env.contains("GIT_ALLOW_PROTOCOL"))
    env.insert("GIT_ALLOW_PROTOCOL", "https:ssh:file");
  git.setProcessEnvironment(env);
  const auto executable = QStandardPaths::findExecutable("git");
  if (executable.isEmpty())
    return "Installing from a Git URL requires Git on PATH.";
  git.start(executable, {"clone", "--depth", "1", "--no-local", "--", repository, destination});
  if (!git.waitForFinished(180000)) {
    git.kill();
    git.waitForFinished(1000);
    return "Could not clone the extension: " + git.errorString();
  }
  if (git.exitStatus() != QProcess::NormalExit || git.exitCode() != 0)
    return "Git clone failed. Check the repository address and permissions.";
  return {};
}

QString copyDirectory(const QDir& source, const QDir& destination) {
  if (!destination.mkpath("."))
    return "Cannot create " + destination.path();
  const auto entries =
      source.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
  for (const auto& entry : entries) {
    if (entry.fileName() == ".git")
      continue;
    const auto target = destination.filePath(entry.fileName());
    if (entry.isSymLink() || (!entry.isFile() && !entry.isDir()))
      return "Extensions must contain regular files and directories: " + entry.filePath();
    if (entry.isDir()) {
      const auto error = copyDirectory(entry.filePath(), target);
      if (!error.isEmpty())
        return error;
    } else if (!QFile::copy(entry.filePath(), target)) {
      return "Could not copy " + entry.filePath();
    }
  }
  return {};
}

QString install(const QString& repository, const QString& subdir) {
  const auto root = extensionDir();
  if (!root.mkpath("."))
    return "Cannot create " + root.absolutePath();
  QTemporaryDir stage(root.filePath(".install-XXXXXX"));
  if (!stage.isValid())
    return stage.errorString();
  QString base = QDir(repository).canonicalPath();
  if (base.isEmpty()) {
    // Git accepts local paths too. Keep a misspelled directory out of git clone.
    const QRegularExpression remote(R"(\A[^/\s:]{2,}:.+)");
    if (!remote.match(repository).hasMatch())
      return "No such extension directory: " + repository;
    base = stage.filePath("repo");
    if (const auto error = cloneRepository(repository, base); !error.isEmpty())
      return error;
    base = QDir(base).canonicalPath();
  }
  const auto source = QDir(QDir(base).filePath(subdir)).canonicalPath();
  if (source.isEmpty() || (source != base && !source.startsWith(base + "/")))
    return "The extension directory must be inside the repository.";
  const auto extension = readExtension(source);
  if (!extension)
    return "Missing or invalid vv-extension.json in " + source;
  if (QDir(stage.path()).canonicalPath().startsWith(source + "/"))
    return "The extension directory cannot contain the installation directory.";
  const QString destination = root.filePath(extension->name);
  if (QFileInfo::exists(destination))
    return "Cannot install over " + destination;
  const auto staging = stage.filePath("extension");
  if (const auto error = copyDirectory(source, staging); !error.isEmpty())
    return error;
  if (!QDir().rename(staging, destination))
    return "Cannot install " + destination;
  std::cout << "Installed " << extension->name.toStdString() << " in " << destination.toStdString()
            << '\n';
  return {};
}

bool isLegacyVtk(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) && file.readLine(256).startsWith("# vtk DataFile");
}

// A viewer or reader consumes the result before the workspace is removed. The CLI
// stages beside its destination so it can publish a completed file by renaming it.
struct Run : QObject {
  explicit Run(const Extension& tool, const QDir& dir = QDir::temp())
      : extension(tool), scalar(tool.scalar), work(dir.filePath(".vv-run-XXXXXX")) {}

  ~Run() override {
    if (process.state() != QProcess::NotRunning) {
      // Waiting for a killed process can emit finished during window destruction.
      disconnect(&process, nullptr, this, nullptr);
      process.kill();
      process.waitForFinished(1000);
    }
  }

  vtkDataSetAttributes* attributes(vtkDataSet* mesh) const {
    return mesh->GetAttributes(scalar.association == FieldAssociation::Point ? vtkDataObject::POINT
                                                                             : vtkDataObject::CELL);
  }

  void chooseScalar(vtkDataSet* mesh) {
    if (scalar.name.empty())
      return;
    auto* data = attributes(mesh);
    const auto& base = extension.scalar.name;
    for (size_t i = 2; data->HasArray(scalar.name.c_str()); ++i)
      scalar.name = base + "-" + std::to_string(i);
  }

  bool confirmResult(ViewerWindow& window, vtkDataSet* mesh) {
    const auto& base = extension.scalar.name;
    const bool conflict = scalar.name != base;
    const auto name = QString::fromStdString(base);
    const auto question = conflict ? QStringLiteral("“%1” already exists. Keep both to add “%2”.")
                                         .arg(name, QString::fromStdString(scalar.name))
                                   : "Show " + (name.isEmpty() ? extension.name : name) + "?";
    const Answer answer = ask(&window,
                              extension.name,
                              question,
                              conflict ? "Keep both" : "Show",
                              conflict ? "Replace" : QString());
    if (answer == Answer::Other) {
      auto* data = attributes(mesh);
      data->RemoveArray(base.c_str());
      data->GetArray(scalar.name.c_str())->SetName(base.c_str());
      data->SetActiveScalars(base.c_str());
      scalar.name = base;
      return true;
    }
    return answer == Answer::Primary;
  }

  QString start(const QString& input) {
    if (!work.isValid())
      return work.errorString();
    if (!QFileInfo(input).isFile())
      return "Missing input file: " + input;
    QStringList args = extension.command;
    const auto program = QDir::fromNativeSeparators(args.takeFirst());
    const auto exe = program.contains('/') ? QDir(extension.directory).absoluteFilePath(program)
                                           : QStandardPaths::findExecutable(program);
    if (exe.isEmpty())
      return "Could not find " + program + " on PATH.";
    if (!scalar.name.empty()) {
      auto env = QProcessEnvironment::systemEnvironment();
      env.insert("VV_SCALAR_NAME", QString::fromStdString(scalar.name));
      process.setProcessEnvironment(env);
    }
    process.setWorkingDirectory(extension.directory);
    process.setProcessChannelMode(QProcess::ForwardedOutputChannel);
    connect(&process, &QProcess::readyReadStandardError, this, [this]() {
      diagnostics = (diagnostics + process.readAllStandardError()).right(2048);
    });
    process.start(exe, args << QFileInfo(input).absoluteFilePath() << output());
    return {};
  }

  QString execute(const QString& input) {
    if (const auto error = start(input); !error.isEmpty())
      return error;
    if (!process.waitForFinished(kRunTimeoutMs))
      return process.errorString();
    return finish();
  }

  QString output() const {
    return work.filePath("output.vtk");
  }

  QString finish(vtkSmartPointer<vtkDataSet>* loaded = nullptr) const {
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
      return "Extension failed.\n" + QString::fromLocal8Bit(diagnostics).trimmed();
    const QFileInfo result(output());
    if (result.isSymLink() || !result.isFile() || !isLegacyVtk(result.filePath()))
      return "The extension did not produce a legacy VTK mesh.";
    if (!loaded && scalar.name.empty())
      return {};
    auto mesh = parser::legacyVtk(output().toStdString());
    if (mesh.parts.size() != 1)
      return "Could not read the mesh produced by " + extension.name + ".";
    if (!scalar.name.empty()) {
      auto* data = attributes(mesh.parts.front());
      auto* values = data->GetArray(scalar.name.c_str());
      if (!values || values->GetNumberOfComponents() != 1)
        return "Missing output scalar " + QString::fromStdString(scalar.name) + ".";
      if (scalar.name != extension.scalar.name && !data->HasArray(extension.scalar.name.c_str()))
        return "The extension removed " + QString::fromStdString(extension.scalar.name) + ".";
    }
    if (loaded)
      *loaded = mesh.parts.front();
    return {};
  }

  const Extension extension;
  ScalarField scalar;
  QTemporaryDir work;
  QByteArray diagnostics;
  QProcess process;
  bool canceled = false; // from the notice, while the process ran
};

void runTransform(ViewerWindow& window, const Extension& extension, QActionGroup* commands) {
  commands->setEnabled(false);
  auto* run = new Run(extension);
  run->setParent(&window);
  // A failure with the extension's own output is read on a card; any other in a notice.
  const auto done = [&window, commands, run](const QString& error) {
    commands->setEnabled(true);
    window.notice().done();
    run->deleteLater();
    if (error.contains('\n'))
      ask(&window, error.section('\n', 0, 0), error.section('\n', 1));
    else if (!error.isEmpty())
      window.notice().post(error, NoticeKind::Error);
  };
  QObject::connect(
      &run->process, &QProcess::errorOccurred, run, [run, done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
          done(run->process.errorString());
      });
  if (!run->work.isValid())
    return done(run->work.errorString());
  const auto input = run->work.filePath("input.vtk");
  vtkSmartPointer<vtkDataSet> source = window.activeMesh();
  if (!source)
    return done("Select a pane with a single mesh to run an extension.");
  auto mesh = window.extensionInput();
  if (!mesh)
    return done("Could not read the current frame.");
  if (!writeMesh(mesh, "vtk", input))
    return done("Could not export the active mesh.");
  run->chooseScalar(mesh);
  const auto changed = [&window, source, revision = source->GetMTime()] {
    return window.activeMesh() != source || source->GetMTime() != revision;
  };
  const auto present = [&window, run, done, changed, visible = window.isVisible()] {
    if (run->canceled || (visible && !window.isVisible()))
      return done({});
    vtkSmartPointer<vtkDataSet> result;
    if (const auto error = run->finish(&result); !error.isEmpty())
      return done(error);
    // Confirming the result or saving a previous one can close the window.
    // Clang's analyzer reports a false use-after-free in Qt 5's QPointer destructor.
    bool active = true;
    QObject guard;
    QObject::connect(run, &QObject::destroyed, &guard, [&active] { active = false; });
    if (!changed()) {
      const bool accepted = run->confirmResult(window, result);
      if (!active)
        return;
      if (!accepted)
        return done({});
    }
    if (changed())
      return done("The active mesh changed. Run the extension again.");
    window.applyResult(result, run->scalar, run->extension.name);
    if (active)
      done({});
  };
  QObject::connect(&run->process,
                   qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                   run,
                   [&window, present]() {
                     window.notice().done();
                     afterQuestion(&window, present);
                   });
  window.notice().post("Running " + extension.name + "…", NoticeKind::Busy, "Cancel", [run]() {
    run->canceled = true;
    run->process.kill();
  });
  if (const auto error = run->start(input); !error.isEmpty())
    return done(error);
  QTimer::singleShot(kRunTimeoutMs, &run->process, &QProcess::kill);
}

int buildExtension(QString agent) {
  QStringList available;
  for (const auto& name : {"claude", "codex", "pi"}) {
    if (!QStandardPaths::findExecutable(name).isEmpty())
      available << name;
  }
  if (available.isEmpty()) {
    std::cerr << "vv: No coding agent found. Add claude, codex or pi to PATH.\n";
    return 1;
  }
  if (agent.isEmpty() && available.size() > 1) {
    std::cout << "Choose an agent (" << available.join(", ").toStdString() << "): " << std::flush;
    std::string choice;
    std::getline(std::cin, choice);
    agent = QString::fromStdString(choice).trimmed();
  } else if (agent.isEmpty()) {
    agent = available.front();
  }
  if (!available.contains(agent)) {
    std::cerr << "vv: Choose an available agent: " << available.join(", ").toStdString() << '\n';
    return 1;
  }

  const QString context =
      "Help me build a vv mesh extension. Ask what I want it to do and wait for my answer "
      "before inspecting or editing this project.\n"
      "Reuse this project's APIs. Give the extension its own directory with a vv-extension.json "
      R"(manifest like {"name":"my-tool","command":["./tool"]}. Names match [a-z][a-z0-9_-]{0,47}.)"
      "\nvv runs the command array without a shell in that directory, appending two absolute "
      "paths for the input and output.vtk. A transform receives a legacy VTK mesh. A reader "
      "declares \"reads\":[\".example\"] in its manifest and receives the original file. "
      "For a scalar output, declare \"pointScalar\":\"regions\" or \"cellScalar\":\"regions\" "
      "and write to the name in VV_SCALAR_NAME so vv can resolve collisions. "
      "Write a legacy VTK mesh preserving unrelated fields. Report errors on stderr and exit "
      "nonzero.\n"
      "Test with vv extension run ./directory INPUT OUTPUT.vtk using a new output path. "
      "VV_EXECUTABLE points to this vv binary. The command vv extension install directory copies "
      "the working directory's files without Git. Make sure dependencies and models still resolve "
      "after installation. Ask before committing or installing.";
  QProcess session;
  auto env = QProcessEnvironment::systemEnvironment();
  env.insert("VV_EXECUTABLE", QCoreApplication::applicationFilePath());
  session.setProcessEnvironment(env);
  session.setInputChannelMode(QProcess::ForwardedInputChannel);
  session.setProcessChannelMode(QProcess::ForwardedChannels);
  session.start(QStandardPaths::findExecutable(agent), {context});
  if (!session.waitForStarted() || !session.waitForFinished(-1) ||
      session.exitStatus() != QProcess::NormalExit) {
    std::cerr << "vv: " << agent.toStdString() << ": " << session.errorString().toStdString()
              << '\n';
    return 1;
  }
  return session.exitCode();
}

QString command(const QStringList& args) {
  if (args.value(0) == "install" && args.size() <= 3)
    return install(args.value(1, "."), args.value(2));
  if (args == QStringList{"list"}) {
    for (const auto& extension : installed())
      std::cout << extension.name.toStdString() << '\t' << extension.directory.toStdString()
                << '\n';
    return {};
  }
  if (args.value(0) == "remove" && args.size() == 2) {
    const auto name = args.at(1);
    if (!installedExtensionNames().contains(name))
      return "Unknown extension: " + name;
    // Remove the whole entry from discovery before deleting any of its files.
    const auto root = extensionDir();
    QTemporaryDir trash(root.filePath(".remove-XXXXXX"));
    if (!trash.isValid())
      return trash.errorString();
    if (!QDir().rename(root.filePath(name), trash.filePath(name)))
      return "Cannot remove " + name;
    if (!trash.remove())
      return "Removed " + name + " but could not clean up " + trash.path();
    std::cout << "Removed " << name.toStdString() << '\n';
    return {};
  }
  const bool overwrite = args.value(1) == "--overwrite-scalar";
  const int tool = overwrite ? 2 : 1;
  if (args.value(0) == "run" && args.size() == tool + 3) {
    const auto name = QDir::fromNativeSeparators(args.at(tool));
    const bool local = name.contains('/') || name == ".";
    const QString dir = local ? name : extensionDir().filePath(name);
    const auto extension = readExtension(dir);
    if (!extension || (!local && (extension->name != name || QFileInfo(dir).isSymLink())))
      return local ? "Missing or invalid vv-extension.json in " + name
                   : "Unknown extension: " + name;

    const QFileInfo destination(args.last());
    if (destination.exists())
      return "Choose a new output path. This file already exists.";
    const bool scalar = !extension->scalar.name.empty();
    if (overwrite && !scalar)
      return "This extension does not declare an output scalar.";
    Run run(*extension, destination.absoluteDir());
    if (!run.work.isValid())
      return run.work.errorString();
    QString input = args.at(tool + 1);
    const bool legacy = input.endsWith(".vtk", Qt::CaseInsensitive) && isLegacyVtk(input);
    if (extension->reads.isEmpty() && (scalar || !legacy)) {
      const auto loaded = loadMeshes({input.toStdString()}, readExtensionMesh);
      // A CLI program may itself understand a format that vv does not recognize.
      if (loaded.ok) {
        if (loaded.meshes.meshes.size() != 1)
          return "A transform requires a single mesh.";
        const auto& mesh = loaded.meshes.meshes.front();
        if (!overwrite)
          run.chooseScalar(mesh);
        if (!legacy) {
          input = run.work.filePath("input.vtk");
          if (!writeMesh(mesh, "vtk", input))
            return "Could not export the input mesh.";
        }
      } else if (scalar || loaded.exitCode != 2) {
        return QString::fromStdString(loaded.error);
      }
    }
    if (const auto error = run.execute(input); !error.isEmpty())
      return error;
    if (!QFile::rename(run.output(), destination.absoluteFilePath()))
      return "Could not save " + args.last();
    return {};
  }
  return kUsage;
}

} // namespace

std::optional<parser::Result> readExtensionMesh(const std::string& filename, std::string& error) {
  const QString path = QString::fromStdString(filename);
  const auto extensions = installed();
  const Extension* reader = nullptr;
  for (const auto& extension : extensions) {
    for (const auto& suffix : extension.reads) {
      if (!path.endsWith(suffix, Qt::CaseInsensitive))
        continue;
      if (reader) {
        error = "Multiple readers for " + filename + ". Choose one with vv extension run.";
        return parser::Result{};
      }
      reader = &extension;
      break;
    }
  }
  if (!reader)
    return std::nullopt;

  Run run(*reader);
  if (const auto failure = run.execute(path); !failure.isEmpty()) {
    error = reader->name.toStdString() + ": " + failure.toStdString();
    return parser::Result{};
  }
  return parser::legacyVtk(run.output().toStdString());
}

int runExtensionCommand(int argc, char* argv[]) {
  QCoreApplication app(argc, argv);
  const auto args = QCoreApplication::arguments().mid(2);
  if (!args.isEmpty() && args.size() <= 2 && (args.last() == "--help" || args.last() == "-h")) {
    std::cout << kUsage << '\n';
    return 0;
  }
  if (args.value(0) == "build" && args.size() <= 2)
    return buildExtension(args.value(1));
  const auto error = command(args);
  if (error.isEmpty())
    return 0;
  std::cerr << "vv: " << error.toStdString() << '\n';
  return 1;
}

QStringList installedExtensionNames() {
  QStringList names;
  for (const auto& extension : installed())
    names << extension.name;
  return names;
}

void setupExtensions(ViewerWindow& window) {
  auto* commands = new QActionGroup(&window);
  const auto refresh = [&window, commands](bool busy) {
    // The window owns Manage extensions. Only the run actions belong to the group.
    qDeleteAll(commands->findChildren<QAction*>());
    if (busy)
      return;
    for (const auto& extension : installed()) {
      if (!extension.reads.isEmpty())
        continue;
      auto* action = commands->addAction("Run extension: " + extension.name);
      window.addAction(action);
      QObject::connect(action, &QAction::triggered, &window, [&window, extension, commands]() {
        runTransform(window, extension, commands);
      });
    }
  };
  commands->addAction(addExtensionMenu(window, refresh));
  refresh(false);
}
