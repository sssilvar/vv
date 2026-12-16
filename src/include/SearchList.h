#pragma once

#include <QIcon>
#include <QSize>
#include <QString>
#include <QWidget>
#include <functional>
#include <optional>
#include <vector>

class QLabel;
class QLineEdit;
class QListWidget;

/// One row of a SearchList.
struct SearchItem {
  QString text;     // what a search matches
  QString detail;   // secondary text, under the text or right-aligned
  QString group;    // a header names the group above its first row
  QString shortcut; // drawn as a key at the right
  QIcon icon;       // in the column left of the text
  QString toolTip;
  bool current = false;        // marked with a check at the right
  std::optional<bool> checked; // a box left of the text that the row turns on and off
  bool enabled = true;         // a disabled row is greyed out and cannot be highlighted or chosen
};

/// A row of a menu or of the command palette and what choosing it does.
struct MenuItem {
  SearchItem row;
  std::function<void()> run;
  // Of a row with a box: flips it and returns what it is now.
  std::function<bool()> toggle = nullptr;
};

/// Rows, grouped under headers, each an optional icon, its text, then its detail and its
/// shortcut right-aligned. Over them, while a placeholder is set, a search field that
/// narrows them to the rows whose text holds the search, ignoring case, the matched run
/// in bold accent. Up and Down move the highlight, Return or a click chooses the
/// highlighted row and Esc cancels. A row with a box toggles instead on a click of its box
/// or on Shift+Return. The search field holds the focus, or the rows without one; focusing
/// the list focuses whichever takes the keys.
class SearchList : public QWidget {
  Q_OBJECT

public:
  explicit SearchList(QWidget* parent = nullptr);

  /// Replace the rows and clear the search. Highlight the current item when requested,
  /// otherwise the first row that can be chosen.
  void setItems(const std::vector<MenuItem>& items, bool preferCurrent);

  /// What the empty search field says; an empty text, as at first, leaves the field out.
  void setPlaceholder(const QString& text);
  /// Check or clear the box of items[index]. Emits nothing.
  void setChecked(int index, bool checked);
  /// While a search leaves 2 to limit rows with boxes, a first row saying label, its %1
  /// their count, that stands for all of them; an empty label, as at first, for none.
  void setMatchesRow(const QString& label, int limit);

  /// Give the keyboard focus to the search field, or to the rows without one.
  void takeFocus();

  /// As tall as the search field and the rows the search shows, as wide as the widest row.
  QSize sizeHint() const override;

signals:
  /// The user chose the row of items[index], as given to setItems.
  void chosen(int index);
  /// The user asked to flip the box of items[index].
  void toggled(int index);
  /// The user chose the row that stands for the rows of these items.
  void matchesChosen(const std::vector<int>& indices);

  /// The user pressed Esc.
  void canceled();

  /// The search changed which rows show, and so the size hint.
  void filtered();

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  void filter(const QString& search);
  bool selectable(int row) const;
  void highlight(int row); // -1 for none
  void moveHighlight(int step);
  void choose(int row);
  void toggle(int row);             // a row without a box is chosen instead
  std::vector<int> matches() const; // the items with a box that the search shows

  QLineEdit* search_ = nullptr;
  QWidget* rule_ = nullptr; // the line under the search field
  QListWidget* rows_ = nullptr;
  QLabel* empty_ = nullptr;
  int start_ = -1;
  QString matchesLabel_;
  int matchesLimit_ = 0;
};
