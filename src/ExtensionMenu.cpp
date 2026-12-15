#include "ExtensionMenu.h"

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoopLocker>
#include <QFileDialog>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QVBoxLayout>
#include <optional>
#include <utility>

namespace {

class ExtensionDialog : public QDialog {
public:
  ExtensionDialog(QMainWindow& window, std::function<void(bool)> refresh)
      : QDialog(&window), refresh_(std::move(refresh)) {
    setWindowTitle("Extensions");
    connect(this, &QDialog::finished, &window, &QWidget::activateWindow);
    auto* layout = new QVBoxLayout(this);
    auto* grid = new QGridLayout(&fields_);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setColumnStretch(0, 1);
    layout->addWidget(&fields_);

    installed_.setObjectName("installedExtensions");
    installed_.setAccessibleName("Installed extensions");
    installed_.setMinimumContentsLength(28);
    installed_.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    grid->addWidget(&installed_, 0, 0);
    remove_.setObjectName("removeExtension");
    grid->addWidget(&remove_, 0, 1);
    source_.setObjectName("extensionSource");
    source_.setPlaceholderText("Git URL or local folder");
    source_.setAccessibleName("Extension source");
    grid->addWidget(&source_, 1, 0);
    auto* browse = new QPushButton("Browse…");
    grid->addWidget(browse, 1, 1);
    folder_.setObjectName("extensionSubdirectory");
    folder_.setPlaceholderText("Subdirectory (optional)");
    folder_.setAccessibleName("Subdirectory");
    grid->addWidget(&folder_, 2, 0);
    grid->addWidget(&install_, 2, 1);
    auto* trust = new QLabel("Install only extensions you trust. They run with your permissions.");
    trust->setWordWrap(true);
    layout->addWidget(trust);
    status_.setTextFormat(Qt::PlainText);
    status_.setWordWrap(true);
    status_.hide();
    layout->addWidget(&status_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(browse, &QPushButton::clicked, this, [this]() {
      const auto path = QFileDialog::getExistingDirectory(this, "Choose an extension folder");
      if (!path.isEmpty()) {
        source_.setText(path);
        folder_.clear();
      }
    });
    install_.setDefault(true);
    install_.setEnabled(false);
    connect(&source_, &QLineEdit::textChanged, this, [this](const QString& text) {
      install_.setEnabled(!text.trimmed().isEmpty());
    });
    connect(&install_, &QPushButton::clicked, this, [this]() {
      run({"extension", "install", source_.text().trimmed(), folder_.text().trimmed()});
    });
    connect(&remove_, &QPushButton::clicked, this, [this]() {
      const auto name = installed_.currentText();
      QMessageBox ask(
          QMessageBox::NoIcon, "Extensions", "Remove “" + name + "”?", QMessageBox::Cancel, this);
      ask.setWindowModality(Qt::WindowModal);
      ask.setDefaultButton(QMessageBox::Cancel);
      auto* remove = ask.addButton("Remove", QMessageBox::DestructiveRole);
      ask.exec();
      if (ask.clickedButton() == remove)
        run({"extension", "remove", name});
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
    if (!running_)
      reload();
    open();
    source_.setFocus();
  }

private:
  void reload() {
    const auto names = installedExtensionNames();
    auto selected = installed_.currentText();
    for (const auto& name : names) {
      if (installed_.findText(name) == -1) {
        selected = name;
        break;
      }
    }
    installed_.clear();
    installed_.addItems(names);
    installed_.setCurrentText(selected);
    if (names.isEmpty())
      installed_.addItem("No extensions installed");
    installed_.setEnabled(!names.isEmpty());
    remove_.setEnabled(!names.isEmpty());
  }

  void run(const QStringList& args) {
    // Let the helper finish cleaning up even if the last viewer window closes.
    running_.emplace();
    fields_.setEnabled(false);
    refresh_(true);
    status_.setText(args.at(1) == "install" ? "Installing…" : "Removing…");
    status_.show();
    diagnostics_.clear();
    process_->start(QCoreApplication::applicationFilePath(), args);
  }

  void finish(const QString& error) {
    if (error.isEmpty() && process_->arguments().at(1) == "install") {
      source_.clear();
      folder_.clear();
    }
    reload();
    status_.setText(error);
    status_.setVisible(!error.isEmpty());
    fields_.setEnabled(true);
    if (isVisible())
      source_.setFocus();
    refresh_(false);
    running_.reset();
  }

  std::function<void(bool)> refresh_;
  QWidget fields_;
  QComboBox installed_;
  QLineEdit source_, folder_;
  QPushButton install_{"Install"}, remove_{"Remove…"};
  QLabel status_;
  std::optional<QEventLoopLocker> running_;
  QByteArray diagnostics_;
  QProcess* const process_ = new QProcess(this);
};

} // namespace

QAction* addExtensionMenu(QMainWindow& window, std::function<void(bool)> refresh) {
  auto* action = new QAction("Manage extensions…", &window);
  ExtensionDialog* dialog = nullptr;
  QObject::connect(action, &QAction::triggered, &window, [&window, dialog, refresh]() mutable {
    if (!dialog)
      dialog = new ExtensionDialog(window, std::move(refresh));
    dialog->manage();
  });
  window.addAction(action);
  return action;
}
