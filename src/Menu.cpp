#include "Menu.h"

#include "OverlayStyle.h"

#include <QBoxLayout>
#include <QEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <algorithm>
#include <utility>

namespace {

constexpr int kMargin = 16; // from the edges of the view
constexpr int kGap = 8;     // between the card and its anchor
constexpr int kMaxHeight = 440;
constexpr int kMinWidth = 168;

} // namespace

QRect globalRect(const QWidget* widget) {
  return {widget->mapToGlobal(QPoint(0, 0)), widget->size()};
}

SearchPopup::SearchPopup(QWidget* parent, const QString& name)
    : Popup(parent, name), list_(new SearchList(card_)) {
  hide();
  auto* column = new QVBoxLayout(card_);
  column->setSpacing(0);
  column->addWidget(list_, 1);
  // A press that no row takes (the card's padding, the scroll bar) would otherwise give
  // the focus to the first parent that takes click focus, the view, and the keys with it.
  setFocusPolicy(Qt::ClickFocus);
  setFocusProxy(list_);

  connect(list_, &SearchList::chosen, this, [this](int index) {
    const auto run = std::move(items_[static_cast<size_t>(index)].run);
    dismiss();
    if (run) {
      run();
    }
  });
  connect(list_, &SearchList::canceled, this, [this]() { dismiss(); });
  connect(list_, &SearchList::filtered, this, [this]() { place(); });
}

void SearchPopup::showItems(std::vector<MenuItem> items, bool preferCurrent) {
  items_ = std::move(items);
  list_->setItems(items_, preferCurrent);
  show();
  raise();
  list_->takeFocus();
}

void SearchPopup::dismiss() {
  if (isHidden()) {
    return;
  }
  hide();
  items_.clear();
  emit closed();
}

Menu::Menu(QWidget* parent) : SearchPopup(parent, QStringLiteral("menu")) {
  setGeometry(parent->rect());
  parent->installEventFilter(this);
  card_->setStyleSheet(overlay::panelStyleSheet(card_->objectName()) +
                       QStringLiteral("QWidget#menuCard { background: %1; }"
                                      "QLineEdit#searchListField { font-size: 13px; }")
                           .arg(overlay::css(overlay::kPopupSurface)));
  card_->layout()->setContentsMargins(6, 6, 6, 6);
  connect(list_, &SearchList::toggled, this, [this](int index) {
    if (const auto& toggle = items_[static_cast<size_t>(index)].toggle) {
      list_->setChecked(index, toggle());
    }
  });
  connect(list_, &SearchList::matchesChosen, this, [this](const std::vector<int>& indices) {
    const auto all = std::move(matches_);
    dismiss();
    if (all) {
      all(indices);
    }
  });
  connect(this, &Menu::closed, this, [this] {
    matches_ = nullptr;
    list_->setMatchesRow({}, 0);
    // Later: a press on one of its buttons may be what closes the menu.
    if (QWidget* header = std::exchange(header_, nullptr)) {
      header->hide();
      card_->layout()->removeWidget(header);
      header->deleteLater();
    }
  });
}

Menu* Menu::of(QWidget* widget) {
  for (QWidget* host = widget;; host = host->parentWidget()) {
    if (auto* menu = host->findChild<Menu*>(QString(), Qt::FindDirectChildrenOnly)) {
      return menu;
    }
    if (host->isWindow()) {
      return new Menu(host);
    }
  }
}

void Menu::open(const QRect& anchor,
                MenuSide side,
                std::vector<MenuItem> items,
                const QString& search,
                QWidget* header) {
  dismiss();
  anchor_ = QRect(mapFromGlobal(anchor.topLeft()), anchor.size());
  side_ = side;
  header_ = header;
  if (header) {
    static_cast<QBoxLayout*>(card_->layout())->insertWidget(0, header);
  }
  list_->setPlaceholder(search);
  list_->setVisible(!items.empty());
  showItems(std::move(items), true);
}

void Menu::offerMatches(const QString& label,
                        int limit,
                        std::function<void(std::vector<int>)> all) {
  matches_ = std::move(all);
  list_->setMatchesRow(label, limit);
}

bool Menu::event(QEvent* ev) {
  // Window shortcuts could change the labels or fields these rows refer to.
  if (ev->type() == QEvent::ShortcutOverride) {
    ev->accept();
    return true;
  }
  if (ev->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(ev)->key() == Qt::Key_Escape) {
    dismiss();
    ev->accept();
    return true;
  }
  return QWidget::event(ev);
}

bool Menu::eventFilter(QObject* watched, QEvent* ev) {
  if (watched == parent() && ev->type() == QEvent::Resize) {
    dismiss(); // what opened it has moved
    setGeometry(parentWidget()->rect());
  }
  return QWidget::eventFilter(watched, ev);
}

void SearchPopup::mousePressEvent(QMouseEvent* ev) {
  dismiss();
  ev->accept();
}

// As wide as its rows and its anchor and as tall as its rows, shortened to stay inside
// the margins.
void Menu::place() {
  const QMargins margins = card_->layout()->contentsMargins();
  // From the list, whose rows change while the card's layout may still hold its old hint.
  QSize wanted = list_->isHidden() ? QSize() : list_->sizeHint();
  if (header_) {
    const QSize header = header_->sizeHint();
    wanted = {std::max(wanted.width(), header.width()), wanted.height() + header.height()};
  }
  wanted += QSize(margins.left() + margins.right(), margins.top() + margins.bottom());
  wanted.setWidth(std::max(wanted.width(), kMinWidth));
  const int limit = std::max(1, this->width() - 2 * kMargin);
  if (side_ == MenuSide::Beside) {
    const int gap = anchor_.isEmpty() ? 0 : kGap;
    const int width = std::min(wanted.width(), limit);
    const int height = std::min({wanted.height(), kMaxHeight, this->height() - 2 * kMargin});
    const int right = anchor_.left() + anchor_.width() + gap;
    const int x = right + width <= this->width() - kMargin ? right : anchor_.left() - gap - width;
    card_->setGeometry(
        std::clamp(x, kMargin, std::max(kMargin, this->width() - kMargin - width)),
        std::clamp(anchor_.top(), kMargin, std::max(kMargin, this->height() - kMargin - height)),
        width,
        std::max(1, height));
    return;
  }
  const int width = std::min(std::max(wanted.width(), anchor_.width()), limit);
  const int above = anchor_.top() - kGap - kMargin;
  const int below = this->height() - kMargin - (anchor_.top() + anchor_.height() + kGap);
  const int tall = std::min(kMaxHeight, wanted.height());
  const bool under = above < tall && below > above;
  const int height = std::max(1, std::min(tall, under ? below : above));
  const int x = std::clamp(anchor_.center().x() - width / 2,
                           kMargin,
                           std::max(kMargin, this->width() - kMargin - width));
  const int y = under ? anchor_.top() + anchor_.height() + kGap : anchor_.top() - kGap - height;
  card_->setGeometry(x, y, width, height);
}
