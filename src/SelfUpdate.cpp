#include "SelfUpdate.h"

#include "version.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QTimer>
#include <QVersionNumber>
#include <iostream>
#include <utility>

namespace {

const QString kMac = QStringLiteral("aarch64-apple-darwin.tar.gz");
const QString kLinux = QStringLiteral("x86_64-unknown-linux-gnu");
const QString kRepo = QStringLiteral("sssilvar/vv");

QSettings settings() {
  return QSettings(QSettings::defaultFormat(), QSettings::UserScope, "vv", "vv");
}

QVersionNumber version(QString tag) {
  if (tag.startsWith('v'))
    tag.remove(0, 1);
  auto number = QVersionNumber::fromString(tag);
  if (number.segmentCount() != 3 || number.toString() != tag)
    return {};
  return number;
}

bool verified(const QString& path, const QString& digest) {
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  return file.open(QIODevice::ReadOnly) && hash.addData(&file) &&
         digest == "sha256:" + QString::fromLatin1(hash.result().toHex());
}

} // namespace

Package Package::current(const QString& binary) {
  const QString arch = QSysInfo::buildCpuArchitecture();
  const QString os = QSysInfo::kernelType();
  if (os == "darwin" && arch == "arm64" && binary.endsWith("/lib/vv/bin/vv"))
    return {binary, kMac};
  if (os == "winnt" && arch == "x86_64" && !qEnvironmentVariableIsEmpty("VV_PORTABLE") &&
      !binary.isEmpty() &&
      QFileInfo(qEnvironmentVariable("VV_PORTABLE_BINARY")) == QFileInfo(binary))
    return {QFileInfo(qEnvironmentVariable("VV_PORTABLE")).canonicalFilePath(),
            "x86_64-windows.exe"};
  if (os == "linux" && arch == "x86_64") {
    const QString image = qEnvironmentVariable("APPIMAGE");
    // A shell inside another AppImage also passes APPIMAGE to its children.
    const QString mount = QDir(qEnvironmentVariable("APPDIR")).canonicalPath();
    if (!image.isEmpty() && !qEnvironmentVariableIsEmpty("APPDIR") && !mount.isEmpty() &&
        binary.startsWith(mount + "/"))
      return {QFileInfo(image).canonicalFilePath(), kLinux + ".AppImage"};
    if (VV_LINUX_RELEASE)
      return {binary, kLinux + "-bin.tar.gz"};
  }
  return {};
}

QString Package::target() const {
  return suffix == kMac ? QDir::cleanPath(executable + "/../..") : executable;
}

QString Package::pendingKey() const {
  return "updates/pending/" +
         QString::fromLatin1(
             QCryptographicHash::hash(executable.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString Package::apply(const std::function<bool()>& relaunch) const {
  if (executable.isEmpty())
    return {};
  auto store = settings();
  const QString key = pendingKey();
  if (!store.contains(key))
    return {};
  const QString parent = QFileInfo(target()).absolutePath();
  QLockFile lock(parent + "/.vv-update.lock");
  if (!lock.tryLock())
    return "Could not lock the installation for updating.";
  store.sync();
  const QStringList pending = store.value(key).toStringList();
  store.remove(key);
  store.sync();
  if (store.status() != QSettings::NoError || pending.size() != 3)
    return "Could not read or clear the pending update.";

  const QString path = pending.at(0);
  if (QFileInfo(path).absolutePath() != parent ||
      !QFileInfo(path).fileName().startsWith(".vv-download-") || QFileInfo(path).isSymLink())
    return "Invalid pending update.";
  QFile download(path);
  if (version(pending.at(1)) <= version(VV_VERSION)) {
    download.remove();
    return {};
  }
  QTemporaryDir work(parent + "/.vv-update-XXXXXX");
  const QString archive = work.filePath(suffix.endsWith(".exe") ? "package.exe" : "package");
  if (!work.isValid() || !download.rename(archive)) {
    download.remove();
    return "Cannot write beside the installed copy of vv.";
  }
  if (!verified(archive, pending.at(2)))
    return "Update checksum failed. Please download the update again.";

  QString fresh = archive;
  if (suffix.endsWith(".tar.gz")) {
    QProcess tar;
    tar.start("tar", {"-xzf", archive, "-C", work.path()});
    if (!tar.waitForFinished(120000) || tar.exitStatus() != QProcess::NormalExit ||
        tar.exitCode() != 0)
      return "Could not unpack the update with tar.";
    fresh = work.filePath(suffix == kMac ? "lib/vv" : "vv");
  }
  if (suffix != kMac && !suffix.endsWith(".exe") &&
      !QFile::setPermissions(fresh, QFile::permissions(executable)))
    return "Cannot set permissions on the updated executable.";
  const QFileInfo next(suffix == kMac ? fresh + "/bin/vv" : fresh);
  if (!next.isFile() || (!suffix.endsWith(".exe") && !next.isExecutable()))
    return "The update has no executable.";

  // A successful exec alone does not mean the loader found Qt and VTK.
  // The Windows launcher unpacks asynchronously, so it cannot report this.
  if (!suffix.endsWith(".exe")) {
    QProcess probe;
    probe.start(next.filePath(), QStringList{"--version"});
    if (!probe.waitForFinished(30000) || probe.exitStatus() != QProcess::NormalExit ||
        probe.exitCode() != 0 ||
        !probe.readAllStandardOutput().startsWith(
            "vv version " + version(pending.at(1)).toString().toLatin1() + " "))
      return "The downloaded version failed its startup check.";
  }

  const QString old = work.filePath("previous");
  QDir dir;
  if (!dir.rename(target(), old))
    return "Cannot replace the installed copy of vv.";
  if (dir.rename(fresh, target())) {
    if (relaunch())
      return {};
    dir.rename(target(), fresh);
  }
  if (!dir.rename(old, target())) {
    work.setAutoRemove(false);
    return "Could not restore vv. The previous copy is at " + old;
  }
  return "Could not install the update. Restored the previous copy.";
}

SelfUpdate::SelfUpdate(Package package) : package_(std::move(package)) {
  connect(&curl_,
          qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
          this,
          &SelfUpdate::complete);
  connect(&curl_, &QProcess::readyReadStandardOutput, this, [this]() {
    if (file_) {
      const auto chunk = curl_.readAllStandardOutput();
      hash_.addData(chunk);
      if (file_->write(chunk) != chunk.size())
        curl_.kill();
    } else if (curl_.bytesAvailable() > 2097152) {
      curl_.kill();
    }
  });
  connect(&curl_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart) {
      file_.reset();
      emit finished("Could not start curl. Check your PATH.", true);
    }
  });
}

SelfUpdate::~SelfUpdate() {
  curl_.disconnect(this);
  cancel();
  curl_.waitForFinished(1000);
}

void SelfUpdate::cancel() {
  canceled_ = true;
  if (curl_.state() != QProcess::NotRunning)
    curl_.kill();
}

void SelfUpdate::fetch(const QString& url) {
  // Keep curl asynchronous without adding a Qt Network/TLS runtime to each package.
  QStringList args{"-q",
                   "-fsSL",
                   "--proto",
                   "=https",
                   "--max-time",
                   file_ ? "900" : "30",
                   "--max-filesize",
                   file_ ? "536870912" : "2097152"};
  canceled_ = false;
  const QString curl = QStandardPaths::findExecutable("curl");
  if (curl.isEmpty()) {
    file_.reset();
    emit finished("Could not find curl. Check your PATH.", true);
    return;
  }
  curl_.start(curl, args << url);
}

void SelfUpdate::check() {
  if (settings().contains(package_.pendingKey())) {
    emit finished("An update is ready for the next launch.", false);
    return;
  }
  fetch("https://api.github.com/repos/" + kRepo + "/releases/latest");
}

void SelfUpdate::download() {
  file_ = std::make_unique<QTemporaryFile>(QFileInfo(package_.target()).absolutePath() +
                                           "/.vv-download-XXXXXX");
  if (!file_->open()) {
    file_.reset();
    emit finished("Cannot write beside the installed copy of vv.", true);
    return;
  }
  hash_.reset();
  fetch("https://github.com/" + kRepo + "/releases/download/" + tag_ + "/" + asset_);
}

void SelfUpdate::complete(int code, QProcess::ExitStatus status) {
  if (canceled_ || status != QProcess::NormalExit || code != 0) {
    file_.reset();
    emit finished("Update request failed. Check your connection and try again.", true);
    return;
  }

  if (file_) {
    auto file = std::move(file_);
    if (!file->flush() || digest_ != "sha256:" + QString::fromLatin1(hash_.result().toHex())) {
      emit finished("Update checksum failed. Please download the update again.", true);
      return;
    }
    QLockFile lock(QFileInfo(file->fileName()).absolutePath() + "/.vv-update.lock");
    if (!lock.tryLock() || settings().contains(package_.pendingKey())) {
      emit finished("Another update is already in progress.", true);
      return;
    }
    auto store = settings();
    store.setValue(package_.pendingKey(), QStringList{file->fileName(), tag_, digest_});
    store.sync();
    if (store.status() != QSettings::NoError) {
      emit finished("Could not save the pending update.", true);
      return;
    }
    file->setAutoRemove(false);
    file.reset();
    lock.unlock();
    emit finished("vv " + version(tag_).toString() + " will be installed on the next launch.",
                  false);
    return;
  }

  const auto release = QJsonDocument::fromJson(curl_.readAllStandardOutput()).object();
  tag_ = release.value("tag_name").toString();
  const auto candidate = version(tag_);
  if (candidate.isNull()) {
    emit finished("Invalid release information from GitHub.", true);
  } else if (candidate <= version(VV_VERSION)) {
    emit finished("vv " VV_VERSION " is up to date.", false);
  } else if (package_.executable.isEmpty()) {
    emit finished("vv " + candidate.toString() +
                      " is available. Update this build the way you installed it.",
                  true);
  } else {
    asset_ = "vv-" + tag_ + "-" + package_.suffix;
    const auto assets = release.value("assets").toArray();
    for (const auto asset : assets) {
      const auto item = asset.toObject();
      if (item.value("name").toString() == asset_) {
        digest_ = item.value("digest").toString();
        if (QRegularExpression("^sha256:[0-9a-f]{64}$").match(digest_).hasMatch()) {
          emit available(candidate.toString());
          return;
        }
      }
    }
    emit finished("No verifiable package is available for this platform.", true);
  }
}

int runSelfUpdate(int argc, char* argv[], const Package& package) {
  if (argc != 2) {
    std::cerr << "Usage: vv update\n";
    return 1;
  }
  QCoreApplication app(argc, argv);
  SelfUpdate update(package);
  QString offered;
  QObject::connect(&update, &SelfUpdate::available, &app, [&](const QString& tag) {
    offered = tag;
    std::cout << "Downloading vv " << tag.toStdString() << '\n';
    update.download();
  });
  QObject::connect(&update, &SelfUpdate::finished, &app, [&](const QString& message, bool error) {
    const QString failure = error               ? message
                            : offered.isEmpty() ? QString()
                                                : package.apply([] { return true; });
    if (!failure.isEmpty())
      std::cerr << "vv: " << failure.toStdString() << '\n';
    else
      std::cout << (offered.isEmpty() ? message.toStdString()
                                      : "Updated vv to " + offered.toStdString())
                << '\n';
    QCoreApplication::exit(failure.isEmpty() ? 0 : 1);
  });
  QTimer::singleShot(0, &update, &SelfUpdate::check);
  return QCoreApplication::exec();
}
