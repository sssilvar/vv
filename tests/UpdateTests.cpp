#include "SelfUpdate.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QMainWindow>
#include <QMenu>
#include <QSettings>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <iostream>

namespace {

const QByteArray kPayload = "synthetic portable executable";
const QByteArray kDigest = QCryptographicHash::hash(kPayload, QCryptographicHash::Sha256).toHex();

QByteArray contents(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class UpdateTests : public QObject {
  Q_OBJECT

  QTemporaryDir install_;
  Package package_{install_.filePath("old vv.exe"), "synthetic.exe"};

private slots:
  void initTestCase() {
    QVERIFY(install_.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, install_.path());
    const auto curl = install_.filePath(QSysInfo::kernelType() == "winnt" ? "curl.exe" : "curl");
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), curl));
    qputenv("PATH",
            QFile::encodeName(install_.path()) + QDir::listSeparator().toLatin1() +
                qgetenv("PATH"));
    QFile old(package_.executable);
    QVERIFY(old.open(QIODevice::WriteOnly));
    QCOMPARE(old.write("old"), 3);
  }

  void offerAndRestart() {
    QMainWindow window;
    window.resize(320, 400);
    window.setCentralWidget(new QWidget);
    QString notice;
    const auto notify = [&](const QString& text, bool) { notice = text; };
    QToolButton icon(&window);
    setupUpdates(window, {icon, notify}, package_, {});
    window.show();
    const auto actions = window.actions();
    QCOMPARE(actions.size(), 2);
    auto* manual = actions.front();
    auto* automatic = actions.back();
    QVERIFY(automatic->isChecked());
    QTRY_VERIFY(icon.isVisible());
    QVERIFY(icon.accessibleName().contains("99.0.0"));
    QVERIFY(!icon.icon().isNull());
    QVERIFY(notice.isEmpty());
    QVERIFY(!window.findChild<QStatusBar*>());
    QCOMPARE(window.centralWidget()->size(), window.size());
    auto* menu = icon.findChild<QMenu*>();
    QVERIFY(menu && !menu->isVisible());
    QTest::mouseClick(&icon, Qt::LeftButton);
    QTRY_VERIFY(menu->isVisible());
    QCOMPARE(menu->actions().size(), 2);
    QVERIFY(menu->actions().front()->text().contains("99.0.0"));
    QTest::mouseClick(menu,
                      Qt::LeftButton,
                      Qt::NoModifier,
                      menu->actionGeometry(menu->actions().back()).center());
    QTRY_VERIFY(icon.isHidden());
    QMainWindow sameDay;
    QToolButton sameDayIcon(&sameDay);
    setupUpdates(sameDay, {sameDayIcon, notify}, package_, {});
    QVERIFY(sameDay.actions().front()->isEnabled());

    automatic->trigger();
    QSettings(QSettings::IniFormat, QSettings::UserScope, "vv", "vv").remove("updates/lastCheck");
    QMainWindow reopened;
    QToolButton reopenedIcon(&reopened);
    setupUpdates(reopened, {reopenedIcon, notify}, package_, {});
    QVERIFY(!reopened.actions().back()->isChecked());
    QVERIFY(reopened.actions().front()->isEnabled());
    manual->trigger();
    QVERIFY(icon.isVisible() && !manual->isEnabled());
    QTest::mouseClick(&icon, Qt::LeftButton);
    QTRY_VERIFY(manual->isEnabled());
    QVERIFY(icon.isHidden() && !menu->isVisible() && notice.isEmpty());

    manual->trigger();
    QTRY_VERIFY(menu->isVisible());
    // The menu outlives both keys. Separate events avoid a false use-after-free
    // in Qt 5's keyClick guard under clang-analyzer 18.
    for (auto key : {Qt::Key_Down, Qt::Key_Return}) {
      QTest::keyPress(menu, key);
      QTest::keyRelease(menu, key);
    }
    QTRY_VERIFY(manual->isEnabled());
    QVERIFY(notice.contains("next launch"));
    QVERIFY(icon.isHidden());
    QCOMPARE(contents(package_.executable), "old");

    bool restarted = false;
    const auto error = package_.apply([&]() {
      restarted = true;
      return true;
    });
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(restarted);
    QCOMPARE(contents(package_.executable), kPayload);
    QVERIFY(package_.apply([] { return false; }).isEmpty());
  }

  void rejectsUnusableUpdates() {
    for (const auto& tag : {"v1.0.0", "v99.0.0-beta", "v99.0.0"}) {
      qputenv("VV_TEST_TAG", tag);
      SelfUpdate check({package_.executable, "missing.exe"});
      QSignalSpy finished(&check, &SelfUpdate::finished);
      check.check();
      QTRY_COMPARE(finished.size(), 1);
      QCOMPARE(finished.first().at(1).toBool(), QByteArray(tag) != "v1.0.0");
    }
  }

  void incompleteDownloadsNeverStage() {
    for (const bool cancel : {true, false}) {
      SelfUpdate update(package_);
      QSignalSpy offered(&update, &SelfUpdate::available);
      QSignalSpy finished(&update, &SelfUpdate::finished);
      update.check();
      QTRY_COMPARE(offered.size(), 1);

      if (!cancel)
        qputenv("VV_TEST_CORRUPT", "1");
      update.download();
      if (cancel)
        update.cancel();
      QTRY_COMPARE(finished.size(), 1);
      qunsetenv("VV_TEST_CORRUPT");
      QVERIFY(finished.first().at(1).toBool());
      QSettings settings(QSettings::IniFormat, QSettings::UserScope, "vv", "vv");
      QVERIFY(!settings.contains(package_.pendingKey()));
      QVERIFY(QDir(install_.path())
                  .entryList({".vv-download-*"}, QDir::Files | QDir::Hidden)
                  .isEmpty());
    }
  }

  void failedRestartAndCorruption() {
    QFile originalFile(package_.executable);
    QVERIFY(originalFile.open(QIODevice::WriteOnly));
    QCOMPARE(originalFile.write("previous"), 8);
    originalFile.close();
    QSettings settings(QSettings::IniFormat, QSettings::UserScope, "vv", "vv");
    for (bool corrupt : {false, true}) {
      QFile file(install_.filePath(".vv-download-test"));
      QVERIFY(file.open(QIODevice::WriteOnly));
      QVERIFY(file.write(corrupt ? QByteArray("tampered") : kPayload) > 0);
      file.close();
      settings.setValue(
          package_.pendingKey(),
          QStringList{file.fileName(), "v99.0.0", "sha256:" + QString::fromLatin1(kDigest)});
      const QByteArray original = contents(package_.executable);
      bool attempted = false;
      const auto error = package_.apply([&]() {
        attempted = true;
        return false;
      });
      QVERIFY(!error.isEmpty());
      QCOMPARE(attempted, !corrupt);
      QCOMPARE(contents(package_.executable), original);
      QVERIFY(!settings.contains(package_.pendingKey()));
    }
  }
};

// A copy on PATH stands in for curl, including the boundary between requests.
int main(int argc, char* argv[]) {
  if (argc > 1 && QByteArray(argv[1]) == "-q") {
    QCoreApplication cli(argc, argv);
    if (cli.arguments().last().endsWith("/latest")) {
      std::cout << R"({"tag_name":")"
                << qEnvironmentVariable("VV_TEST_TAG", "v99.0.0").toStdString()
                << R"(","assets":[{"name":"vv-v99.0.0-synthetic.exe","digest":"sha256:)"
                << kDigest.constData() << R"("}]})";
    } else {
      std::cout << (qEnvironmentVariableIsSet("VV_TEST_CORRUPT") ? "invalid"
                                                                 : kPayload.constData());
    }
    return 0;
  }
  QApplication app(argc, argv);
  UpdateTests tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "UpdateTests.moc"
