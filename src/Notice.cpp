#include "Notice.h"

#include "OverlayStyle.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QPainter>
#include <QPen>
#include <QRectF>
#include <QTimer>
#include <QToolButton>
#include <QVariant>
#include <QVariantAnimation>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {

constexpr int kMargin = 16; // from the parent's sides
constexpr int kMaxWidth = 520;
constexpr double kPadX = 14.0;
constexpr double kPadY = 8.0;
constexpr double kRadius = 10.0;
constexpr double kMark = 6.0;     // the dot before an error's text
constexpr double kSpinner = 12.0; // before a busy notice's
constexpr double kMarkGap = 8.0;
// Qt reports no reduced-motion preference on every platform, so the fades stay short.
constexpr std::chrono::milliseconds kFadeIn{120};
constexpr std::chrono::milliseconds kFadeOut{200};

double markWidth(NoticeKind kind) {
  return kind == NoticeKind::Info ? 0.0 : (kind == NoticeKind::Error ? kMark : kSpinner) + kMarkGap;
}

} // namespace

Notice::Notice(QWidget* parent) : QWidget(parent) {
  setObjectName("notice");
  setAttribute(Qt::WA_TransparentForMouseEvents, true);
  setAttribute(Qt::WA_NoMousePropagation, true);
  setFocusPolicy(Qt::NoFocus);
  setVisible(false);
  parent->installEventFilter(this);

  button_ = new QToolButton(this);
  button_->setFocusPolicy(Qt::NoFocus);
  button_->setCursor(Qt::PointingHandCursor);
  button_->setStyleSheet(
      QStringLiteral("QToolButton { background: transparent; color: %1; border: none;"
                     "  border-radius: 6px; padding: 2px 8px; font-size: 12px; }"
                     "QToolButton:hover { background: %2; }")
          .arg(overlay::css(overlay::kAccentBright), overlay::css(overlay::kHover)));
  connect(button_, &QToolButton::clicked, this, [this]() {
    auto run = std::move(shown_.run);
    button_->setEnabled(false);
    if (shown_.kind != NoticeKind::Busy) {
      hold_->start(0);
    } else if (busy_) {
      busy_->run = {};
    }
    if (run) {
      run();
    }
  });

  fade_ = new QVariantAnimation(this);
  connect(fade_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
    opacity_ = value.toDouble();
    update();
  });
  connect(fade_, &QVariantAnimation::finished, this, [this]() {
    if (opacity_ <= 0.0) {
      hide();
      spinner_->stop();
    }
  });
  hold_ = new QTimer(this);
  hold_->setSingleShot(true);
  connect(hold_, &QTimer::timeout, this, [this]() {
    if (busy_) {
      show(*busy_);
    } else {
      fadeTo(0.0, kFadeOut);
    }
  });
  spinner_ = new QTimer(this);
  spinner_->setInterval(40);
  connect(spinner_, &QTimer::timeout, this, [this]() {
    spin_ = (spin_ + 24) % 360;
    update();
  });
}

void Notice::post(const QString& message,
                  NoticeKind kind,
                  const QString& action,
                  std::function<void()> run) {
  const Message next{message, kind, action, std::move(run)};
  if (kind == NoticeKind::Busy) {
    busy_ = next;
  }
  show(next);
}

void Notice::done() {
  if (std::exchange(busy_, std::nullopt) && shown_.kind == NoticeKind::Busy) {
    // The operation can be destroyed before the notice finishes fading.
    shown_.run = {};
    button_->setEnabled(false);
    fadeTo(0.0, kFadeOut);
  }
}

void Notice::show(const Message& message) {
  shown_ = message;
  button_->setText(message.action);
  button_->setEnabled(static_cast<bool>(message.run));
  button_->setVisible(!message.action.isEmpty());
  setAttribute(Qt::WA_TransparentForMouseEvents, message.action.isEmpty());
  place();
  QWidget::show();
  fadeTo(1.0, kFadeIn);
  if (message.kind == NoticeKind::Busy) {
    hold_->stop();
    spinner_->start();
  } else {
    spinner_->stop();
    hold_->start(kFadeIn + (message.kind == NoticeKind::Error ? errorDuration_ : infoDuration_));
  }
  update();
}

void Notice::setDuration(NoticeKind kind, std::chrono::milliseconds duration) {
  (kind == NoticeKind::Error ? errorDuration_ : infoDuration_) = duration;
}

void Notice::setTop(int top) {
  top_ = top;
  place();
}

bool Notice::eventFilter(QObject* watched, QEvent* event) {
  if (watched == parent() && event->type() == QEvent::Resize) {
    place();
  }
  return QWidget::eventFilter(watched, event);
}

void Notice::place() {
  const QSize hint = sizeHint();
  const int width =
      std::min({hint.width(), kMaxWidth, std::max(1, parentWidget()->width() - 2 * kMargin)});
  setGeometry((parentWidget()->width() - width) / 2, top_, width, hint.height());
  const QSize button = button_->sizeHint();
  button_->setGeometry(width - static_cast<int>(kPadX) / 2 - button.width(),
                       (hint.height() - button.height()) / 2,
                       button.width(),
                       button.height());
}

QFont Notice::textFont() const {
  QFont face = font();
  face.setPixelSize(12);
  return face;
}

QSize Notice::sizeHint() const {
  const QFontMetricsF metrics(textFont());
  const double action = shown_.action.isEmpty() ? 0.0 : button_->sizeHint().width();
  return {static_cast<int>(std::ceil(2.0 * kPadX + markWidth(shown_.kind) +
                                     metrics.horizontalAdvance(shown_.text) + action)),
          static_cast<int>(std::ceil(2.0 * kPadY + metrics.height()))};
}

void Notice::fadeTo(double opacity, std::chrono::milliseconds duration) {
  fade_->stop();
  fade_->setStartValue(opacity_);
  fade_->setEndValue(opacity);
  fade_->setDuration(static_cast<int>(duration.count()));
  fade_->start();
}

void Notice::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setOpacity(opacity_);
  p.setPen(QPen(overlay::solidBorder(overlay::kSurfaceBorder), 1.0));
  p.setBrush(overlay::kSurface);
  p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), kRadius, kRadius);
  if (shown_.kind == NoticeKind::Error) {
    p.setPen(Qt::NoPen);
    p.setBrush(overlay::kError);
    p.drawEllipse(QRectF(kPadX, (height() - kMark) / 2.0, kMark, kMark));
  } else if (shown_.kind == NoticeKind::Busy) {
    p.setPen(QPen(overlay::kAccentBright, 1.6, Qt::SolidLine, Qt::RoundCap));
    p.setBrush(Qt::NoBrush);
    p.drawArc(
        QRectF(kPadX, (height() - kSpinner) / 2.0, kSpinner, kSpinner), -spin_ * 16, 270 * 16);
  }
  const double left = kPadX + markWidth(shown_.kind);
  const double right = shown_.action.isEmpty() ? width() - kPadX : button_->x();
  const QFont face = textFont();
  const QRectF box(left, 0.0, std::max(0.0, right - left), height());
  p.setFont(face);
  p.setPen(overlay::kText);
  p.drawText(box,
             Qt::AlignLeft | Qt::AlignVCenter,
             QFontMetricsF(face).elidedText(shown_.text, Qt::ElideMiddle, box.width()));
}
