#include "ScalarPager.h"

#include "LucideIcon.h"
#include "OverlayStyle.h"

#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QSize>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

namespace {
constexpr int kListIconSize = 14;
constexpr int kListIconGap = 2;
constexpr int kBadgeGap = 6;
constexpr int kStepIconSize = 20;
constexpr int kMargin = 6;

enum class Direction { Previous, Next };

// The name block is fixed so the pager keeps its size while names of different lengths
// page through; the playback bar's is narrower, leaving its timeline the room.
struct Metrics {
  int nameWidth;
  int buttonSize;
};

Metrics metricsFor(PagerPlacement placement) {
  return placement == PagerPlacement::Capsule ? Metrics{236, 36} : Metrics{160, 32};
}
} // namespace

SpaceAction spaceAction(Qt::KeyboardModifiers modifiers, bool timeSeries) {
  if (modifiers.testFlag(kStepBackModifier)) {
    return SpaceAction::PreviousField;
  }
  if (timeSeries && !modifiers.testFlag(Qt::ShiftModifier)) {
    return SpaceAction::PlayPause;
  }
  return SpaceAction::NextField;
}

ScalarPager::ScalarPager(PagerPlacement placement, SpaceAction space, QWidget* parent)
    : QWidget(parent), placement_(placement) {
  const Metrics metrics = metricsFor(placement);
  const bool capsule = placement == PagerPlacement::Capsule;
  overlay::setupOverlay(this, QStringLiteral("scalarPager"));
  setAttribute(Qt::WA_StyledBackground, capsule);
  const QString surface =
      capsule ? QStringLiteral("QWidget#scalarPager { background: %1; border: 1px solid %2;"
                               "  border-radius: %3px; }"
                               "QWidget#scalarPager[active=\"true\"] { border-color: %4; }")
                    .arg(overlay::css(overlay::kSurface),
                         overlay::css(overlay::solidBorder(overlay::kSurfaceBorder)),
                         QString::number(metrics.buttonSize / 2 + kMargin),
                         overlay::css(overlay::kAccent))
              : QString();
  setStyleSheet(surface +
                QStringLiteral("QToolButton { background: transparent; border: none;"
                               "  border-radius: 12px; }"
                               "QToolButton#scalarPagerStep { border-radius: %1px; }"
                               "QToolButton:hover { background: %2; }"
                               "QToolButton:pressed, QToolButton:checked { background: %3; }"
                               "QLabel#scalarPagerTitle { color: %4; font-size: 13px;"
                               "  font-weight: 600; }"
                               "QLabel#scalarPagerDetail { color: %5; font-size: 11px; }")
                    .arg(QString::number(metrics.buttonSize / 2),
                         overlay::css(overlay::kHover),
                         overlay::css(overlay::kSelected),
                         overlay::css(overlay::kText),
                         overlay::css(overlay::kTextSecondary)));

  auto* row = new QHBoxLayout(this);
  row->setContentsMargins(capsule ? kMargin : 0, kMargin, capsule ? kMargin : 0, kMargin);
  row->setSpacing(capsule ? 4 : 2);

  const auto spaceWith = [](Qt::KeyboardModifier modifier) {
    return QKeySequence(static_cast<int>(modifier) | Qt::Key_Space)
        .toString(QKeySequence::NativeText);
  };
  const auto makeButton = [&](Direction direction) {
    const bool forward = direction == Direction::Next;
    auto* button = new QToolButton(this);
    button->setObjectName("scalarPagerStep");
    button->setIcon(
        lucideIcon(forward ? Lucide::ChevronRight : Lucide::ChevronLeft, kStepIconSize));
    button->setIconSize(QSize(kStepIconSize, kStepIconSize));
    // Keeps focus on the viewport, so Space keeps working instead of pressing the button.
    button->setFocusPolicy(Qt::NoFocus);
    button->setFixedSize(metrics.buttonSize, metrics.buttonSize);
    const QString name = forward ? QStringLiteral("Next field") : QStringLiteral("Previous field");
    QString keys = spaceWith(kStepBackModifier);
    if (forward) {
      keys =
          space == SpaceAction::NextField ? QStringLiteral("Space") : spaceWith(Qt::ShiftModifier);
    }
    button->setAccessibleName(name);
    button->setToolTip(QStringLiteral("%1 (%2)").arg(name, keys));
    connect(button, &QToolButton::clicked, this, [this, forward]() {
      emit stepRequested(forward ? 1 : -1);
    });
    return button;
  };

  // The name, its kind and the position badge let clicks through to the button under them.
  name_ = new QToolButton(this);
  name_->setAccessibleName(QStringLiteral("Fields"));
  name_->setFocusPolicy(Qt::NoFocus);
  name_->setFixedHeight(capsule ? metrics.buttonSize : 44);
  text_ = new QWidget(name_);
  QWidget* text = text_;
  text->setFixedWidth(metrics.nameWidth);
  text->setAttribute(Qt::WA_TransparentForMouseEvents, true);
  title_ = new QLabel(text);
  title_->setObjectName("scalarPagerTitle");
  auto* listIcon = new QLabel(text);
  listIcon->setPixmap(lucideIcon(Lucide::ChevronDown, kListIconSize, overlay::kTextSecondary)
                          .pixmap(kListIconSize, kListIconSize));
  detail_ = new QLabel(text);
  detail_->setObjectName("scalarPagerDetail");
  position_ = overlay::badge(capsule ? static_cast<QWidget*>(name_) : text);
  position_->setObjectName("scalarPagerPosition");
  position_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
  auto* titleRow = new QHBoxLayout;
  titleRow->setSpacing(kListIconGap);
  titleRow->addWidget(title_);
  titleRow->addWidget(listIcon);
  titleRow->addStretch(1);
  auto* lines = new QVBoxLayout(text);
  lines->setContentsMargins(0, 0, 0, 0);
  lines->setSpacing(capsule ? 0 : 3);
  lines->addLayout(titleRow);
  auto* content = new QHBoxLayout(name_);
  content->setSpacing(10);
  content->addWidget(text);
  if (capsule) {
    lines->addWidget(detail_);
    content->setContentsMargins(10, 0, 8, 1);
    content->addWidget(position_, 0, Qt::AlignVCenter);
  } else {
    auto* detailRow = new QHBoxLayout;
    detailRow->setSpacing(kBadgeGap);
    detailRow->addWidget(detail_);
    detailRow->addWidget(position_);
    detailRow->addStretch(1);
    lines->addLayout(detailRow);
    content->setContentsMargins(8, 0, 8, 0);
  }
  connect(name_, &QToolButton::clicked, this, [this]() { emit listRequested(); });

  previous_ = makeButton(Direction::Previous);
  next_ = makeButton(Direction::Next);
  explode_ = new QToolButton(this);
  explode_->setObjectName("scalarPagerStep");
  explode_->setAccessibleName(QStringLiteral("Exploded view"));
  explode_->setToolTip(QStringLiteral("Exploded view: every field side by side (T)"));
  explode_->setIcon(lucideIcon(Lucide::LayoutGrid, kStepIconSize));
  explode_->setIconSize(QSize(kStepIconSize, kStepIconSize));
  explode_->setCheckable(true);
  explode_->setFocusPolicy(Qt::NoFocus);
  explode_->setFixedSize(metrics.buttonSize, metrics.buttonSize);
  connect(explode_, &QToolButton::clicked, this, [this]() { emit explodeRequested(); });
  row->addWidget(previous_);
  row->addWidget(name_);
  row->addWidget(next_);
  row->addWidget(explode_);
  fitName();
}

void ScalarPager::setExploded(bool exploded, bool several) {
  explode_->setChecked(exploded && several);
  explode_->setEnabled(several);
}

void ScalarPager::setActive(bool active) {
  overlay::setStyleFlag(this, "active", active);
}

void ScalarPager::fitName() {
  // A tool button sizes to its own text and icon, not to the labels inside it.
  name_->layout()->invalidate();
  name_->setFixedWidth(name_->layout()->minimumSize().width());
  layout()->invalidate();
}

void ScalarPager::setPage(const QString& title, const QString& detail, int position, int count) {
  // The first page is set before the labels are shown; polishing applies the style
  // sheet's fonts so the elision and the badge measure with them.
  title_->ensurePolished();
  detail_->ensurePolished();
  position_->ensurePolished();
  pageTitle_ = title;
  pageDetail_ = detail;
  positioned_ = count > 0;
  previous_->setEnabled(positioned_);
  next_->setEnabled(positioned_);
  // As wide as the last position, so paging never resizes the pager.
  position_->setText(QStringLiteral("%1 / %1").arg(count));
  position_->setMinimumWidth(position_->sizeHint().width());
  position_->setText(QStringLiteral("%1 / %2").arg(position).arg(count));
  fitWidth(widthLimit_);
}

QSize ScalarPager::fitWidth(int width) {
  widthLimit_ = width;
  int nameWidth = metricsFor(placement_).nameWidth;
  if (placement_ == PagerPlacement::Capsule) {
    position_->setVisible(positioned_);
    text_->setFixedWidth(0);
    fitName();
    int available = width - sizeHint().width();
    if (available < 80 && positioned_) {
      position_->hide();
      fitName();
      available = width - sizeHint().width();
    }
    nameWidth = std::clamp(available, kListIconSize, nameWidth);
    text_->setFixedWidth(nameWidth);
  }
  const int titleWidth = std::max(0, nameWidth - kListIconSize - kListIconGap);
  const QString shown = title_->fontMetrics().elidedText(pageTitle_, Qt::ElideMiddle, titleWidth);
  title_->setText(shown);
  int detailWidth = nameWidth;
  if (placement_ == PagerPlacement::PlaybackBar) {
    position_->setVisible(positioned_);
    detailWidth -= positioned_ ? position_->minimumWidth() + kBadgeGap : 0;
  }
  detail_->setText(detail_->fontMetrics().elidedText(pageDetail_, Qt::ElideRight, detailWidth));
  fitName();
  const QString hint = QStringLiteral("Choose the fields shown");
  name_->setToolTip(shown == pageTitle_ ? hint : pageTitle_ + QLatin1Char('\n') + hint);
  return sizeHint();
}
