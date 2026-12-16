#include "Question.h"

#include "OverlayStyle.h"

#include <QCheckBox>
#include <QEvent>
#include <QEventLoop>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace {

constexpr int kWidth = 400;
constexpr int kMargin = 16;
const QColor kDim(0, 0, 0, 110);

} // namespace

Sheet::Sheet(QWidget* window, const QString& name) : Popup(window, name) {
  setGeometry(window->rect());
  card_->setStyleSheet(
      overlay::panelStyleSheet(card_->objectName()) +
      QStringLiteral("QWidget#%1 { background: %2; }"
                     "QScrollArea#sheetScroll, QWidget#sheetBody { background: transparent; }"
                     "QLabel, QCheckBox { color: %4; font-size: 12px; }"
                     "QLabel#sheetTitle { color: %3; font-size: 14px; font-weight: 600; }"
                     "QLabel#sheetName { color: %3; }"
                     "QLabel[error=\"true\"] { color: %9; }"
                     "QPushButton { background: %5; color: %3; border: 1px solid transparent;"
                     "  border-radius: 8px; padding: 6px 14px; font-size: 12px; }"
                     "QPushButton:hover { background: %6; }"
                     "QPushButton:focus { border-color: %7; }"
                     "QPushButton:disabled { color: %4; }"
                     "QPushButton#sheetPrimary { background: %8; color: white; }"
                     "QPushButton#sheetPrimary:disabled { background: %5; color: %4; }"
                     "QLineEdit { background: %5; color: %3; border: 1px solid transparent;"
                     "  border-radius: 8px; padding: 6px 10px; font-size: 12px;"
                     "  selection-background-color: %8; }"
                     "QLineEdit:focus { border-color: %7; }")
          .arg(card_->objectName(),
               overlay::css(overlay::kPopupSurface),
               overlay::css(overlay::kText),
               overlay::css(overlay::kTextSecondary),
               overlay::css(overlay::kHover),
               overlay::css(overlay::kSelected),
               overlay::css(overlay::kAccentBright),
               overlay::css(overlay::kAccent),
               overlay::css(overlay::kError)));
  auto* column = new QVBoxLayout(card_);
  column->setContentsMargins(18, 16, 18, 14);
  column->setSpacing(16);
  auto* scroll = overlay::panelScrollArea(card_, QStringLiteral("sheetScroll"));
  auto* content = new QWidget;
  content->setObjectName("sheetBody");
  body_ = new QVBoxLayout(content);
  body_->setContentsMargins(0, 0, 0, 0);
  body_->setSpacing(6);
  scroll->setWidget(content);
  column->addWidget(scroll, 1);
  answers_ = new QHBoxLayout;
  answers_->setSpacing(8);
  column->addLayout(answers_);
  content->installEventFilter(this);
  window->installEventFilter(this);
}

QPushButton* Sheet::button(const QString& text, bool primary) {
  auto* push = new QPushButton(text);
  push->setAutoDefault(false);
  push->setCursor(Qt::PointingHandCursor);
  if (primary) {
    push->setObjectName("sheetPrimary");
  }
  return push;
}

void Sheet::present(QWidget* initialFocus) {
  disconnect(restoreFocus_);
  if (auto* previous = window()->focusWidget())
    restoreFocus_ = connect(this, &Sheet::dismissed, previous, qOverload<>(&QWidget::setFocus));
  place();
  show();
  raise();
  if (auto* target = initialFocus ? initialFocus : default_)
    target->setFocus(Qt::PopupFocusReason);
}

void Sheet::dismiss() {
  hide();
  emit dismissed();
}

void Sheet::place() {
  const int width = std::min(kWidth, std::max(1, this->width() - 2 * kMargin));
  const auto margins = card_->layout()->contentsMargins();
  const int contentWidth = std::max(1, width - margins.left() - margins.right());
  const int wanted = margins.top() + body_->totalHeightForWidth(contentWidth) +
                     card_->layout()->spacing() + answers_->sizeHint().height() + margins.bottom();
  const int height = std::min(wanted, std::max(1, this->height() - 2 * kMargin));
  card_->setGeometry(
      (this->width() - width) / 2, std::max(kMargin, (this->height() - height) / 3), width, height);
}

bool Sheet::event(QEvent* ev) {
  // Every key is the sheet's while it shows: none reaches a shortcut of the window.
  if (ev->type() == QEvent::ShortcutOverride) {
    ev->accept();
    return true;
  }
  if (ev->type() == QEvent::KeyPress) {
    const int key = static_cast<QKeyEvent*>(ev)->key();
    if (key == Qt::Key_Escape) {
      dismiss();
    } else if (key == Qt::Key_Return || key == Qt::Key_Enter) {
      auto* focused = qobject_cast<QPushButton*>(focusWidget());
      if (QPushButton* target = focused ? focused : default_) {
        target->click();
      }
    }
    return true;
  }
  return QWidget::event(ev);
}

bool Sheet::eventFilter(QObject* watched, QEvent* ev) {
  if (watched == parent() && ev->type() == QEvent::Resize) {
    setGeometry(parentWidget()->rect());
    place();
  } else if (watched == parent() && ev->type() == QEvent::Hide && !isHidden()) {
    dismiss();
  } else if (watched != parent() && ev->type() == QEvent::LayoutRequest) {
    place(); // what the card shows changed height
  }
  return QWidget::eventFilter(watched, ev);
}

void Sheet::paintEvent(QPaintEvent*) {
  QPainter(this).fillRect(rect(), kDim);
}

void Sheet::mousePressEvent(QMouseEvent*) {
  dismiss();
}

namespace {

class Card : public Sheet {
public:
  Card(QWidget* window,
       const QString& title,
       const QString& detail,
       const QString& primary,
       const QString& other,
       bool offerSkip)
      : Sheet(window, QStringLiteral("question")) {
    auto* heading = new QLabel(title);
    heading->setObjectName("sheetTitle");
    heading->setTextFormat(Qt::PlainText);
    heading->setWordWrap(true);
    body()->addWidget(heading);
    if (!detail.isEmpty()) {
      auto* message = new QLabel(detail);
      message->setTextFormat(Qt::PlainText);
      message->setWordWrap(true);
      body()->addWidget(message);
    }
    if (offerSkip) {
      skip_ = new QCheckBox(QStringLiteral("Don't ask again"));
      body()->addWidget(skip_);
    }
    const auto answer = [this](const QString& text, Answer given, bool filled = false) {
      QPushButton* push = button(text, filled);
      connect(push, &QPushButton::clicked, this, [this, given] {
        answer_ = given;
        dismiss();
      });
      answers()->addWidget(push);
      return push;
    };
    if (!other.isEmpty()) {
      answer(other, Answer::Other);
    }
    answers()->addStretch(1);
    QPushButton* chosen = answer(primary.isEmpty() && other.isEmpty() ? QStringLiteral("Close")
                                                                      : QStringLiteral("Cancel"),
                                 Answer::Cancel);
    if (!primary.isEmpty()) {
      chosen = answer(primary, Answer::Primary, true);
    }
    setDefault(chosen);
  }

  Answer result(bool* dontAskAgain) const {
    if (dontAskAgain && answer_ == Answer::Primary)
      *dontAskAgain = skip_->isChecked();
    return answer_;
  }

private:
  Answer answer_ = Answer::Cancel;
  QCheckBox* skip_ = nullptr;
};

QWidget* question(QWidget* window) {
  return window->findChild<QWidget*>(QStringLiteral("question"), Qt::FindDirectChildrenOnly);
}

} // namespace

void afterQuestion(QWidget* window, std::function<void()> ready) {
  if (const auto* card = question(window)) {
    // Wait for ask() to delete the card. Its caller may immediately ask another question.
    QObject::connect(
        card,
        &QObject::destroyed,
        window,
        [window, ready = std::move(ready)]() mutable { afterQuestion(window, std::move(ready)); },
        Qt::QueuedConnection);
  } else {
    ready();
  }
}

Answer ask(QWidget* over,
           const QString& title,
           const QString& detail,
           const QString& primary,
           const QString& other,
           bool* dontAskAgain) {
  if (dontAskAgain)
    *dontAskAgain = false;
  QWidget* window = over->window();
  if (question(window)) {
    return Answer::Cancel;
  }
  QEventLoop loop;
  auto* card = new Card(window, title, detail, primary, other, dontAskAgain != nullptr);
  QObject::connect(card, &Sheet::dismissed, &loop, &QEventLoop::quit);
  QObject::connect(card, &QObject::destroyed, &loop, [&card, &loop] {
    card = nullptr;
    loop.quit();
  });
  card->present();
  if (card && !card->isHidden())
    loop.exec();
  const Answer answer = card ? card->result(dontAskAgain) : Answer::Cancel;
  delete card;
  return answer;
}
