#include "CommandPalette.h"

#include "KeyHints.h"
#include "OverlayStyle.h"

#include <QColor>
#include <QFrame>
#include <QHBoxLayout>
#include <QLayout>
#include <QMargins>
#include <QPainter>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace {

constexpr int kWidth = 580;
constexpr int kMargin = 16;
constexpr int kMaxHeight = 480;
constexpr int kFooterGap = 4; // above the rule over the footer
const QColor kDim(0, 0, 0, 110);

} // namespace

CommandPalette::CommandPalette(QWidget* parent)
    : SearchPopup(parent, QStringLiteral("commandPalette")) {
  card_->setStyleSheet(
      overlay::panelStyleSheet(card_->objectName()) +
      QStringLiteral("QWidget#commandPaletteCard { background: %1; }"
                     "QLineEdit#searchListField { font-size: 17px; }"
                     "QFrame#commandPaletteRule { background: %2; }"
                     "QLabel#keyCap { color: %3; border: 1px solid %4; border-radius: 4px;"
                     "  padding: 0 4px; }")
          .arg(overlay::css(overlay::kPopupSurface),
               overlay::css(overlay::kSurfaceBorder),
               overlay::css(overlay::kText),
               overlay::css(overlay::solidBorder(overlay::kSelectedBorder))));

  auto* column = static_cast<QVBoxLayout*>(card_->layout());
  column->setContentsMargins(8, 8, 8, 0);
  list_->setPlaceholder(QStringLiteral("Search fields, colors and commands"));
  column->addSpacing(kFooterGap);
  auto* rule = new QFrame(card_);
  rule->setObjectName("commandPaletteRule");
  rule->setFixedHeight(1);
  column->addWidget(rule);

  footer_ = new QWidget(card_);
  auto* hints = new QHBoxLayout(footer_);
  hints->setContentsMargins(6, 8, 6, 10);
  KeyHints::addTo(hints,
                  {{{QStringLiteral("Up"), QStringLiteral("Down")}, QStringLiteral("navigate")},
                   {{QStringLiteral("Return")}, QStringLiteral("select")},
                   {{QStringLiteral("Esc")}, QStringLiteral("close")}});
  hints->addStretch(1);
  column->addWidget(footer_);
}

void CommandPalette::open(std::vector<MenuItem> items) {
  showItems(std::move(items), false);
}

void CommandPalette::paintEvent(QPaintEvent*) {
  QPainter(this).fillRect(rect(), kDim);
}

void CommandPalette::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  place();
}

// Centered across, a sixth of the way down, as tall as the rows the search shows.
void CommandPalette::place() {
  const int width = std::min(kWidth, std::max(1, this->width() - 2 * kMargin));
  const int top = std::max(kMargin, height() / 6);
  // From the parts, whose hints change while the card's layout may still hold its old one.
  const QMargins margins = card_->layout()->contentsMargins();
  const int wanted = margins.top() + list_->sizeHint().height() + kFooterGap + 1 +
                     footer_->sizeHint().height() + margins.bottom();
  const int height = std::max(1, std::min({wanted, kMaxHeight, this->height() - top - kMargin}));
  card_->setGeometry((this->width() - width) / 2, top, width, height);
}
