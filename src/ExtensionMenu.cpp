#include "ExtensionMenu.h"

#include "OverlayStyle.h"
#include "Question.h"

#include <QAction>
#include <QCoreApplication>
#include <QEventLoopLocker>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QProcess>
#include <QPushButton>
#include <QVBoxLayout>
#include <optional>
#include <utility>

namespace {

class ExtensionSheet : public Sheet {
public:
  ExtensionSheet(QMainWindow& window, std::function<void(bool)> refresh)
      : Sheet(&window, QStringLiteral("extensions")), refresh_(std::move(refresh)) {
    auto* title = new QLabel(QStringLiteral("Extensions"));
    title->setObjectName("sheetTitle");
    body()->addWidget(title);
    fields_ = new QWidget;
    body()->addWidget(fields_);
    auto* fields = new QVBoxLayout(fields_);
    fields->setContentsMargins(0, 4, 0, 0);
    fields->setSpacing(8);
    installed_ = new QVBoxLayout;
    installed_->setSpacing(2);
    fields->addLayout(installed_);

    auto* source = new QHBoxLayout;
    source->setSpacing(8);
    source_ = new QLineEdit(fields_);
    source_->setObjectName("extensionSource");
    source_->setPlaceholderText(QStringLiteral("Git URL or local folder"));
    source_->setAccessibleName(QStringLiteral("Extension source"));
    source->addWidget(source_, 1);
    QPushButton* browse = button(QStringLiteral("Browse…"));
    source->addWidget(browse);
    fields->addLayout(source);
    folder_ = new QLineEdit(fields_);
    folder_->setObjectName("extensionSubdirectory");
    folder_->setPlaceholderText(QStringLiteral("Subdirectory (optional)"));
    folder_->setAccessibleName(QStringLiteral("Subdirectory"));
    fields->addWidget(folder_);

    auto* trust = new QLabel(
        QStringLiteral("Install only extensions you trust. They run with your permissions."));
    trust->setWordWrap(true);
    body()->addWidget(trust);
    status_ = new QLabel;
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    status_->hide();
    body()->addWidget(status_);
    answers()->addStretch(1);
    close_ = button(QStringLiteral("Close"));
    answers()->addWidget(close_);
    install_ = button(QStringLiteral("Install"), true);
    install_->setEnabled(false);
    answers()->addWidget(install_);
    setDefault(install_);
    hide();

    connect(close_, &QPushButton::clicked, this, [this]() { dismiss(); });
    connect(browse, &QPushButton::clicked, this, [this]() {
      const auto path = QFileDialog::getExistingDirectory(this, "Choose an extension folder");
      if (!path.isEmpty()) {
        source_->setText(path);
        folder_->clear();
      }
    });
    connect(source_, &QLineEdit::textChanged, this, [this](const QString& text) {
      install_->setEnabled(!text.trimmed().isEmpty());
    });
    connect(install_, &QPushButton::clicked, this, [this]() {
      run({"extension", "install", source_->text().trimmed(), folder_->text().trimmed()});
    });
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("GIT_TERMINAL_PROMPT", "0");
    process_->setProcessEnvironment(env);
    process_->setStandardOutputFile(QProcess::nullDevice());
    connect(process_, &QProcess::readyReadStandardError, this, [this]() {
      diagnostics_ = (diagnostics_ + process_->readAllStandardError()).right(2048);
    });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
      if (error == QProcess::FailedToStart)
        finish(process_->errorString());
    });
    connect(process_,
            qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this,
            [this](int code, QProcess::ExitStatus status) {
              if (code == 0 && status == QProcess::NormalExit)
                return finish({});
              const auto error = QString::fromLocal8Bit(diagnostics_).trimmed().section('\n', -1);
              finish(error.isEmpty() ? "Extension command failed." : error);
            });
  }

  void manage() {
    if (!isHidden())
      return;
    if (running_)
      return present(close_);
    reload();
    present(source_);
  }

private:
  void reload() {
    while (QLayoutItem* row = installed_->takeAt(0)) {
      delete row->widget();
      delete row;
    }
    const auto names = installedExtensionNames();
    for (const auto& name : names) {
      auto* row = new QWidget(fields_);
      auto* line = new QHBoxLayout(row);
      line->setContentsMargins(0, 0, 0, 0);
      auto* label = new QLabel(name, row);
      label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      label->setToolTip(name);
      label->setObjectName("sheetName");
      label->setTextFormat(Qt::PlainText);
      line->addWidget(label, 1);
      QPushButton* remove = button(QStringLiteral("Remove"));
      remove->setAccessibleName("Remove " + name);
      line->addWidget(remove);
      connect(remove, &QPushButton::clicked, this, [this, name]() {
        if (ask(this, "Remove “" + name + "”?", {}, {}, "Remove") == Answer::Other)
          run({"extension", "remove", name});
      });
      installed_->addWidget(row);
    }
    if (names.isEmpty())
      installed_->addWidget(new QLabel(QStringLiteral("No extensions installed"), fields_));
  }

  void say(const QString& text, bool error) {
    overlay::setStyleFlag(status_, "error", error);
    status_->setText(text);
    status_->setVisible(!text.isEmpty());
  }

  void run(const QStringList& args) {
    // Let the helper finish cleaning up even if the last viewer window closes.
    running_.emplace();
    close_->setFocus();
    fields_->setEnabled(false);
    install_->setEnabled(false);
    refresh_(true);
    say(args.at(1) == "install" ? "Installing…" : "Removing…", false);
    diagnostics_.clear();
    process_->start(QCoreApplication::applicationFilePath(), args);
  }

  void finish(const QString& error) {
    if (error.isEmpty() && process_->arguments().at(1) == "install") {
      source_->clear();
      folder_->clear();
    }
    fields_->setEnabled(true);
    install_->setEnabled(!source_->text().trimmed().isEmpty());
    reload();
    say(error, true);
    if (isVisible())
      source_->setFocus();
    refresh_(false);
    running_.reset();
  }

  std::function<void(bool)> refresh_;
  QWidget* fields_ = nullptr;
  QVBoxLayout* installed_ = nullptr;
  QLineEdit* source_ = nullptr;
  QLineEdit* folder_ = nullptr;
  QPushButton* close_ = nullptr;
  QPushButton* install_ = nullptr;
  QLabel* status_ = nullptr;
  std::optional<QEventLoopLocker> running_;
  QByteArray diagnostics_;
  QProcess* const process_ = new QProcess(this);
};

} // namespace

QAction* addExtensionMenu(QMainWindow& window, std::function<void(bool)> refresh) {
  auto* action = new QAction("Manage extensions…", &window);
  ExtensionSheet* sheet = nullptr;
  QObject::connect(action, &QAction::triggered, &window, [&window, sheet, refresh]() mutable {
    if (!sheet)
      sheet = new ExtensionSheet(window, std::move(refresh));
    sheet->manage();
  });
  window.addAction(action);
  return action;
}
