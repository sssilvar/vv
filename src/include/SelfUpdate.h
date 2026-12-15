#pragma once

#include <QCryptographicHash>
#include <QProcess>
#include <QTemporaryFile>
#include <functional>
#include <memory>
#include <utility>

struct Package {
  QString executable;
  QString suffix;

  static Package current(const QString& binary);
  QString target() const;
  QString pendingKey() const;
  // Empty on success or when there is nothing to apply. A failed relaunch restores the old copy.
  QString apply(const std::function<bool()>& relaunch) const;
};

class SelfUpdate : public QObject {
  Q_OBJECT

public:
  explicit SelfUpdate(Package package);
  ~SelfUpdate() override;
  void check();
  void download();
  void cancel();

signals:
  void available(const QString& tag);
  void finished(const QString& message, bool error);

private:
  void complete(int code, QProcess::ExitStatus status);
  void fetch(const QString& url);

  Package package_;
  QString tag_;
  QString asset_;
  QString digest_;
  std::unique_ptr<QTemporaryFile> file_;
  QCryptographicHash hash_{QCryptographicHash::Sha256};
  bool canceled_ = false;
  QProcess curl_;
};

int runSelfUpdate(int argc, char* argv[], const Package& package);

class QMainWindow;
class QToolButton;

struct UpdateButton {
  using Notify = std::function<void(const QString&, bool)>;
  UpdateButton(QToolButton& button, Notify callback) : icon(button), notify(std::move(callback)) {}

  QToolButton& icon;
  Notify notify;
};

void setupUpdates(QMainWindow& window,
                  UpdateButton button,
                  const Package& package,
                  const QString& failure);
