#pragma once

#include "ColorControl.h"

#include <QColor>
#include <QContextMenuEvent>
#include <QFont>
#include <QImage>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QToolButton>
#include <QWidget>
#include <array>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

/// How much a legend shows, from the whole card down to a strip for a small tile.
enum class LegendForm {
  Full,    // the name, the kind under it, then a row per category or the bar over its values
  Compact, // the name and kind on one line, then category chips or the bar between its values
  Minimal, // swatches, or the bar between its values; the name is in the tooltip
};

/// What typing a text into a label's field would do.
struct LabelCheck {
  enum Kind {
    Fine,    // Return and leaving the field both take it
    Merges,  // Return takes it and merges two labels; leaving the field drops it
    Invalid, // the field stays open
  };
  Kind kind = Fine;
  QString hint; // shown under the labels while the field is open
};
/// The form of the legend in a tile of this size, in logical pixels: Full from
/// 560 x 400, Compact from 260 x 160, Minimal below.
LegendForm legendFormFor(const QSize& panel);

/// Legend card for a colored field: the field name, a one-line summary, then
/// either one row per category or a gradient bar across the full range.
///
///   - Click the gradient or right-click the card to choose or reverse its colormap.
///   - Drag a bar handle to clip the color range; double-click a clip value to edit it.
///   - Click a swatch to recolor it. While annotating the whole row selects the label,
///     and its right-click menu offers the color picker.
///   - With setEditable the categories are labels: click one to select it, double-click
///     it to rename it, drag it to another place, right-click it for more, and add one on
///     the last row. The legend only asks; its owner changes the labels.
///   - Among several tiles, drag the name onto another tile to trade places with it, or
///     click the button after the name to take the field off the view.
///
/// The compact and minimal forms show what fits: categories as chips or swatches, with a
/// +N chip whose tooltip lists the rest.
class ColorBarWidget;
// What Save snapshot writes: frame, the view's framebuffer at devicePixelRatio, with the
// mesh identities and legends painted where they sit on the view, as they look on screen
// without their buttons.
QImage snapshotWithLegends(QImage frame,
                           qreal devicePixelRatio,
                           const std::vector<ColorBarWidget*>& legends,
                           const std::vector<QWidget*>& panels = {});
class ColorBarWidget : public ColorControl {
  Q_OBJECT
  friend class ViewerTests;
  friend class UiTests; // reads handle positions to drive them with simulated input
  friend QImage snapshotWithLegends(QImage,
                                    qreal,
                                    const std::vector<ColorBarWidget*>&,
                                    const std::vector<QWidget*>&);

public:
  explicit ColorBarWidget(QWidget* parent = nullptr);
  ~ColorBarWidget() override;

  /// Set the full scalar range (global min/max).
  void setRange(double min, double max);

  /// Set the current clip window.  Values are clamped to [globalMin, globalMax].
  void setClipRange(double lower, double upper);

  /// Keep a typed bound's meaningful digits, or restore range-based rounding. Emits nothing.
  void setClipValueFormat(Bound bound, ValueFormat format);

  /// Field name, elided in the middle when it does not fit.
  void setTitle(const QString& title);

  /// Line under the title, e.g. "Cells · 3 categories".
  void setSubtitle(const QString& subtitle);

  /// Switch to categorical mode: one row per category, in this order. The clip handles
  /// are hidden.
  void setCategorical(std::vector<LegendEntry> entries);
  /// Makes the categories labels to edit, or plain categories again with a null check.
  /// check says what a text typed for an entry would do; entry -1 is a new label.
  void setEditable(std::function<LabelCheck(int entry, const QString& text)> check);
  /// Select a row (-1 clears it). Only the annotation target needs the full list.
  void setSelectedLabel(int entry, bool annotating);
  void chooseShortcut(int digit);
  /// Whether the name's line offers Undo and Save.
  void setUnsaved(bool undo, bool save);
  /// Opens the field over an entry's row with its value or its name selected.
  void editLabel(int entry, bool value);
  void cancelLabelEdit() {
    closeLabelEditor(false, false);
  }
  using ColorControl::showCategoryMenu;

  /// Restore continuous gradient mode.
  void clearCategorical();

  /// The palettes a category's menu offers, with the field's current one checked; none
  /// until set.
  void setPalettes(std::vector<PaletteOption> palettes, const QString& current);

  /// Colormap of the continuous gradient and its color outside the clip window, as
  /// the mesh is drawn with them.
  void setColormap(const ColormapChoice& colormap);

  void setForm(LegendForm value);
  /// Whether the legend is one of several that can be moved and taken off: its name's
  /// line then ends in a button and drags. Not in the minimal form, which has no name.
  void setArrangeable(bool on);
  LegendForm form() const {
    return form_;
  }

  /// The card's size in its form inside bounds: Full and Compact give up category rows,
  /// and every form narrows, to stay inside.
  QSize fittedSize(const QSize& bounds) const;

  /// Sets the form for a tile of this size and returns the card's size there: at
  /// most a quarter of the panel, below its middle and margin inside its other edges.
  /// Category cards use at most a fifth of its height when a row fits.
  QSize fitPanel(const QSize& panel, int margin);

  /// Card size that shows every category row, or chip in the compact form.
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

signals:
  void sizeHintChanged();
  /// The button after the name was clicked.
  void removeRequested();
  /// The name's line was dragged and let go at this point of the screen.
  void droppedAt(const QPoint& globalPos);
  /// A click or number key selected a label.
  void labelChosen(int entry);
  /// Text was entered for a label, as "2 LAA"; entry -1 adds one. Never Invalid text, and
  /// Merges text only from Return.
  void labelTyped(int entry, const QString& text);
  /// A label was dragged to another's place.
  void labelMoved(int from, int to);
  /// A label was right-clicked; row is its row on the screen.
  void labelMenuRequested(int entry, const QRect& row);
  void undoRequested();
  void saveRequested();

protected:
  bool event(QEvent* ev) override;
  bool eventFilter(QObject* watched, QEvent* ev) override;
  void paintEvent(QPaintEvent* ev) override;
  void mousePressEvent(QMouseEvent* ev) override;
  void mouseMoveEvent(QMouseEvent* ev) override;
  void mouseReleaseEvent(QMouseEvent* ev) override;
  void mouseDoubleClickEvent(QMouseEvent* ev) override;
  void resizeEvent(QResizeEvent* ev) override;
  void contextMenuEvent(QContextMenuEvent* ev) override;
  void leaveEvent(QEvent* ev) override;

private:
  double globalMin_ = 0.0;
  double globalMax_ = 1.0;
  double clipMin_ = 0.0;
  double clipMax_ = 1.0;
  std::array<ValueFormat, 2> clipValueFormats_{};
  QString title_;
  QString subtitle_;

  bool categorical_ = false;
  LegendForm form_ = LegendForm::Full;
  ColormapChoice colormap_;
  enum Handle { None, Lower, Upper };
  Handle dragHandle_ = None;
  Handle hoverHandle_ = None;
  Handle editHandle_ = None;
  int hoverEntry_ = -1;
  QLineEdit* inlineEditor_ = nullptr;
  QToolButton* remove_ = nullptr; // after the name, while arrangeable
  QToolButton* undo_ = nullptr;   // before it, while there is something to undo
  QToolButton* save_ = nullptr;   // and to save
  bool arrangeable_ = false;
  bool undoable_ = false;
  bool unsaved_ = false;
  bool plain_ = false; // while a snapshot draws it: no row that adds a label
  std::function<LabelCheck(int, const QString&)> checkLabel_; // set while editable
  int selected_ = -1;
  bool annotating_ = false;
  static constexpr int kNoEntry = -2;
  QLineEdit* labelEditor_ = nullptr;
  int editing_ = kNoEntry; // the entry labelEditor_ is open for; -1 while adding
  QString hint_;           // what checkLabel_ says about the editor's text
  bool hintError_ = false;
  int pressEntry_ = kNoEntry; // the label a press began on
  QPointF pressPos_;
  int dropEntry_ = kNoEntry;             // where that label would go once the press became a drag
  std::optional<QPointF> moveFrom_;      // where a press on the name's line began
  bool moving_ = false;                  // that press became a drag
  std::array<double, 2> valueColumns_{}; // lower and upper values beside the bar

  // Where each category shows, an empty rectangle for one left out, and the +N chip.
  struct CategoryLayout {
    std::vector<QRectF> entries;
    QRectF add;  // the last row of an editable list
    QRectF more; // empty when every category shows
    int hidden = 0;
    int rows = 0;
  };

  QFont titleFont() const;
  QFont labelFont() const;
  QFont smallFont() const;
  double pad() const;
  double knobHeight() const;
  double headerHeight() const;               // the compact form's line holding the name and kind
  bool onNameLine(const QPointF& pos) const; // where a drag moves the legend
  void placeButtons();                       // at the end of the name's line
  double buttonsWidth() const;
  bool editable() const {
    return categorical_ && checkLabel_ != nullptr;
  }
  // An entry that is a label: not NaN's row, which has no value to paint with.
  bool isLabel(int entry) const {
    return editable() && entry >= 0 && entry < static_cast<int>(catEntries_.size()) &&
           !catEntries_[static_cast<size_t>(entry)].value.isEmpty();
  }
  // Keep the editable list open on the annotation target, even in a comparison.
  bool listed() const {
    return editable() && (annotating_ || editing_ != kNoEntry || !arrangeable_);
  }
  int rowCount() const; // the categories, and the row that adds one
  double hintHeight() const;
  void checkEditor();
  void closeLabelEditor(bool commit, bool byReturn);
  double bodyTop() const;    // below the title and subtitle
  double fullHeight() const; // of the Full form with every category row
  QRectF bodyRect() const;
  QRectF barRect() const;
  bool valuesBeside() const; // the clip values fit beside the bar
  QString valueText(double value) const;
  QString roundedValueText(double value) const;
  void updateValueColumns();
  double valueToX(double value) const;
  double xToValue(double x) const;
  std::array<QRectF, 2> clipValueRects() const; // lower, upper; empty when not shown
  Handle hitTestValue(const QPointF& pos) const;
  Handle hitTestHandle(const QPointF& pos) const;
  CategoryLayout categoryLayout() const;
  // Compact chips or minimal swatches flowed into body, at most maxRows rows of them.
  CategoryLayout flowCategories(const QRectF& body, int maxRows) const;
  double chipWidth(int entry) const;
  QRectF swatchRect(const CategoryLayout& layout, int entry) const;
  static int categoryAt(const CategoryLayout& layout, const QPointF& pos); // -1 outside
  QString hiddenCategories(const CategoryLayout& layout) const;

  void showColormapMenu(const QPoint& globalPos);
  void showOverflowMenu(const CategoryLayout& layout, const QPoint& globalPos);
  void setClipValue(Handle handle, double value);
  void showInlineEditor(Handle handle);
  void commitInlineEditor();
};
