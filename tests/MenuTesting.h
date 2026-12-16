#pragma once

#include <QListWidget>
#include <QStringList>
#include <QTest>
#include <QWidget>

// The rows of the menu open in the window of widget; null while none is.
inline QListWidget* menuRows(const QWidget* widget) {
  const auto* menu = widget->window()->findChild<QWidget*>(QStringLiteral("menu"));
  return menu && !menu->isHidden() ? menu->findChild<QListWidget*>() : nullptr;
}

// What the rows of the open menu say, group headers included.
inline QStringList menuTexts(const QWidget* widget) {
  QStringList texts;
  const QListWidget* rows = menuRows(widget);
  for (int row = 0; rows && row < rows->count(); ++row) {
    if (!rows->item(row)->isHidden()) {
      texts << rows->item(row)->text();
    }
  }
  return texts;
}

// Return goes to the search field when present, otherwise to the list. Both outlive
// dismissal, so we can send both events without Qt 5's keyClick lifetime guard.
inline bool activateMenuRow(QListWidget* rows) {
  if (!rows || !rows->currentItem())
    return false;
  auto* target = rows->parentWidget()->focusProxy();
  if (!target)
    return false;
  QTest::keyPress(target, Qt::Key_Return);
  QTest::keyRelease(target, Qt::Key_Return);
  return true;
}

// Chooses the visible row named text, even in a window that is off screen.
inline bool chooseMenuRow(const QWidget* widget, const QString& text) {
  QListWidget* rows = menuRows(widget);
  for (int row = 0; rows && row < rows->count(); ++row) {
    QListWidgetItem* item = rows->item(row);
    if (item->text() == text && !item->isHidden()) {
      rows->setCurrentItem(item);
      return activateMenuRow(rows);
    }
  }
  return false;
}
