#pragma once

#include <QPushButton>
#include <QString>
#include <QWidget>

// Clicks the answer that says text on the question open over the window of widget; false
// while none is open or none says so. ask() returns from its own event loop, so call
// this from a timer started before the question is asked.
inline bool answerQuestion(const QWidget* widget, const QString& text) {
  const auto* question =
      widget->window()->findChild<QWidget*>(QStringLiteral("question"), Qt::FindDirectChildrenOnly);
  if (!question || question->isHidden()) {
    return false;
  }
  for (QPushButton* button : question->findChildren<QPushButton*>()) {
    if (button->text() == text) {
      button->click();
      return true;
    }
  }
  return false;
}
