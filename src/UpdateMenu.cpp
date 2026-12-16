#include "LucideIcon.h"
#include "Menu.h"
#include "OverlayStyle.h"
#include "SelfUpdate.h"

#include <QAction>
#include <QDateTime>
#include <QMainWindow>
#include <QSettings>
#include <QToolButton>
#include <utility>

namespace {

class UpdateMenu : public QObject {
public:
  UpdateMenu(QMainWindow& window,
             UpdateButton button,
             const Package& package,
             const QString& failure)
      : QObject(&button.icon), button_(std::move(button)), update_(package) {
    auto& icon = button_.icon;
    overlay::setupOverlay(&icon, "updateButton");
    icon.hide();
    icon.setFocusPolicy(Qt::TabFocus);
    icon.setIconSize({20, 20});
    icon.setStyleSheet(
        QStringLiteral("QToolButton { background: %1; border: 1px solid %2; border-radius: 11px; }"
                       "QToolButton:hover { background: %3; }"
                       "QToolButton:focus { border-color: %4; }"
                       "QToolButton:pressed { background: %5; }")
            .arg(overlay::css(overlay::kSurface),
                 overlay::css(overlay::solidBorder(overlay::kSurfaceBorder)),
                 overlay::css(overlay::solidBorder(overlay::kHover)),
                 overlay::css(overlay::kAccentBright),
                 overlay::css(overlay::solidBorder(overlay::kSelected))));
    connect(&icon, &QToolButton::clicked, this, [this]() {
      if (check_.isEnabled()) {
        openMenu();
      } else {
        silent_ = true;
        button_.icon.hide();
        update_.cancel();
      }
    });

    window.addAction(&check_);
    window.addAction(&automatic_);
    automatic_.setCheckable(true);
    automatic_.setChecked(settings_.value("updates/automatic", true).toBool());
    connect(&automatic_, &QAction::toggled, this, [this](bool enabled) {
      settings_.setValue("updates/automatic", enabled);
      if (!enabled && silent_)
        update_.cancel();
    });
    connect(&check_, &QAction::triggered, this, [this]() {
      busy("Cancel update check");
      update_.check();
    });
    connect(&update_, &SelfUpdate::available, this, [this](const QString& tag) {
      check_.setEnabled(true);
      download_.setText("Download vv " + tag);
      showIcon(Lucide::MonitorDown, "vv " + tag + " available");
      if (!silent_)
        openMenu();
      silent_ = false;
    });
    connect(&download_, &QAction::triggered, this, [this]() {
      busy("Cancel download");
      update_.download();
    });
    connect(&update_, &SelfUpdate::finished, this, [this](const QString& message, bool error) {
      check_.setEnabled(true);
      button_.icon.hide();
      if (!silent_)
        button_.notify(message, error);
      silent_ = false;
    });

    const auto now = QDateTime::currentDateTimeUtc();
    const auto last = settings_.value("updates/lastCheck").toDateTime();
    if (!failure.isEmpty()) {
      button_.notify(failure, true);
    } else if (automatic_.isChecked() && !package.executable.isEmpty() &&
               (!last.isValid() || last > now || last.addDays(1) <= now)) {
      settings_.setValue("updates/lastCheck", now);
      check_.setEnabled(false);
      silent_ = true;
      update_.check();
    }
  }

private:
  void openMenu() {
    SearchItem download;
    download.text = download_.text();
    SearchItem later;
    later.text = "Later";
    Menu::of(&button_.icon)
        ->open(globalRect(&button_.icon),
               MenuSide::Over,
               {{download, [this]() { download_.trigger(); }},
                {later, [this]() { button_.icon.hide(); }}});
  }

  void busy(const QString& text) {
    check_.setEnabled(false);
    showIcon(Lucide::X, text);
  }

  void showIcon(Lucide symbol, const QString& text) {
    auto& icon = button_.icon;
    icon.setToolTip(text);
    icon.setAccessibleName(text);
    icon.setIcon(lucideIcon(symbol, icon.iconSize().width(), overlay::kAccentBright));
    icon.show();
  }

  UpdateButton button_;
  QSettings settings_{QSettings::defaultFormat(), QSettings::UserScope, "vv", "vv"};
  SelfUpdate update_;
  QAction check_{"Check for updates", this};
  QAction automatic_{"Check for updates automatically", this};
  QAction download_{this};
  bool silent_ = false;
};

} // namespace

void setupUpdates(QMainWindow& window,
                  UpdateButton button,
                  const Package& package,
                  const QString& failure) {
  new UpdateMenu(window, std::move(button), package, failure);
}
