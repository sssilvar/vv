#pragma once

#include "OverlayStyle.h"
#include "SearchList.h"

#include <QRect>
#include <QWidget>
#include <functional>
#include <vector>

class QMouseEvent;

/// Where a menu's card goes from what opened it.
enum class MenuSide {
  Over,   // above it and centered on it, or below where more of the rows fit
  Beside, // right of it from its top, or left where that does not fit
};

/// What a widget covers on screen, for a menu that opens from it.
QRect globalRect(const QWidget* widget);

/// Menus and the command palette dismiss before running a choice, which can open another.
class SearchPopup : public overlay::Popup {
  Q_OBJECT

public:
  void dismiss();

signals:
  void closed();

protected:
  SearchPopup(QWidget* parent, const QString& name);
  void showItems(std::vector<MenuItem> items, bool preferCurrent);
  void mousePressEvent(QMouseEvent* ev) override;
  virtual void place() = 0;

  SearchList* list_;
  std::vector<MenuItem> items_;
};

/// vv's menu: rows on a card inside the view, in place of a window of the platform's.
/// While open it covers its parent, so a press beside the card closes it instead of
/// reaching what lies under it; Esc and a resize of the parent close it too. A row with
/// a box toggles and leaves the menu open.
class Menu : public SearchPopup {
  Q_OBJECT

public:
  /// Covers parent, which every menu opened from one of its children then shows in.
  explicit Menu(QWidget* parent);

  /// The menu of the nearest ancestor of widget that has one, made over widget's window
  /// when none does.
  static Menu* of(QWidget* widget);

  /// Show items, the first current or checked one highlighted, from anchor, a rectangle of
  /// the screen. The item the user picks runs after the menu closed, so it may open the
  /// menu again for a second level. search is the placeholder of a search field over the
  /// rows, which an empty one leaves out. header shows over everything and is deleted when
  /// the menu closes.
  void open(const QRect& anchor,
            MenuSide side,
            std::vector<MenuItem> items,
            const QString& search = {},
            QWidget* header = nullptr);

  /// The same from a point of the screen, as a context menu opens at the pointer.
  void openAt(const QPoint& at,
              std::vector<MenuItem> items,
              const QString& search = {},
              QWidget* header = nullptr) {
    open(QRect(at, QSize(0, 0)), MenuSide::Beside, std::move(items), search, header);
  }

  /// For the open menu, whose rows have boxes: while its search leaves several of them, at
  /// most limit, a first row saying label, its %1 their count, that closes the menu and
  /// runs all with their items' indices.
  void offerMatches(const QString& label, int limit, std::function<void(std::vector<int>)> all);

protected:
  bool event(QEvent* ev) override;
  bool eventFilter(QObject* watched, QEvent* ev) override;

private:
  void place() override;

  QWidget* header_ = nullptr;
  std::function<void(std::vector<int>)> matches_;
  QRect anchor_; // in this widget's coordinates
  MenuSide side_ = MenuSide::Over;
};
