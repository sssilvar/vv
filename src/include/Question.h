#pragma once

#include "OverlayStyle.h"

#include <QString>
#include <QWidget>
#include <functional>

class QHBoxLayout;
class QPushButton;
class QVBoxLayout;

/// A card over the dimmed window. Its body scrolls while the answers stay in view.
/// Esc and a press beside the card dismiss it. Return clicks the focused button or
/// the default one, and the window's shortcuts wait.
class Sheet : public overlay::Popup {
  Q_OBJECT

public:
  /// The object names are name for the sheet and name + "Card" for its card.
  Sheet(QWidget* window, const QString& name);
  void present(QWidget* initialFocus = nullptr);

signals:
  void dismissed();

protected:
  QVBoxLayout* body() const {
    return body_;
  }
  QHBoxLayout* answers() const {
    return answers_;
  }
  /// A button of the card, in its style; primary is the filled one.
  QPushButton* button(const QString& text, bool primary = false);
  void setDefault(QPushButton* choice) {
    default_ = choice;
  }
  void dismiss();

  bool event(QEvent* ev) override;
  bool eventFilter(QObject* watched, QEvent* ev) override;
  void paintEvent(QPaintEvent* ev) override;
  void mousePressEvent(QMouseEvent* ev) override;

private:
  void place();
  QMetaObject::Connection restoreFocus_;
  QVBoxLayout* body_ = nullptr;
  QHBoxLayout* answers_ = nullptr;
  QPushButton* default_ = nullptr;
};

enum class Answer { Cancel, Other, Primary };

/// Run now, or after the window's current question returns. The window owns the callback.
void afterQuestion(QWidget* window, std::function<void()> ready);

/// Wait for an answer while processing events. A second question in the same window
/// returns Cancel. Return defaults to primary, or to Cancel when primary is empty.
/// Without primary or other, the only button is Close.
/// Passing dontAskAgain shows a checkbox. Its value is returned only for Primary.
Answer ask(QWidget* over,
           const QString& title,
           const QString& detail,
           const QString& primary = {},
           const QString& other = {},
           bool* dontAskAgain = nullptr);
