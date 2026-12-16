#pragma once

#include "Menu.h"

class QPaintEvent;
class QResizeEvent;

/// Searches what the window gives it, e.g. its fields, colormaps and commands, on a card
/// over its dimmed parent: a large search field, the matches grouped under headers, and
/// the keys in a footer. Choosing a row closes the palette, then runs it; a disabled row
/// is greyed out and never runs. A click beside the card closes it.
class CommandPalette : public SearchPopup {
  Q_OBJECT

public:
  explicit CommandPalette(QWidget* parent = nullptr);

  /// Show items, the first that can run highlighted, and focus the search; set the
  /// geometry first.
  void open(std::vector<MenuItem> items);

protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

private:
  void place() override;
  QWidget* footer_ = nullptr;
};
