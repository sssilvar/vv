#pragma once

#include "Colormaps.h"

#include <QColor>
#include <QIcon>
#include <QWidget>
#include <optional>
#include <utility>
#include <vector>

/// A palette a categorical field can take, as the Color panel and the legend's menu offer it.
struct PaletteOption {
  QString id; // a CategoryPalette id, or kCustomPaletteId
  QString label;
  QString detail;             // for its tooltip
  std::vector<QColor> colors; // the field's first categories under it
};

/// A category as a legend or the Color panel lists it.
struct LegendEntry {
  QString value; // as its array stores it: "2"
  QColor color;
  QString name = {};   // "LAA"; empty without one
  bool present = true; // on the mesh; a label still waiting for its first cell is not
  int shortcut = 0;    // 1 through 9 while annotating, 0 for none
  QString alias = {};  // e.g. an implicit #rrggbb; the editor still needs the number
  const QString& displayValue() const {
    return alias.isEmpty() ? value : alias;
  }
  /// "2 LAA", "2" without a name, or the name of a row that is no value, as NaN's.
  QString text() const {
    return value.isEmpty()  ? name
           : name.isEmpty() ? displayValue()
                            : value + QLatin1Char(' ') + name;
  }
};
/// colors side by side in a rounded rect of size.
QIcon paletteIcon(const std::vector<QColor>& colors, const QSize& size);

/// "Sequential", "Diverging" or "Cyclic".
QString colormapGroupName(ColormapGroup group);

/// The colormap's gradient, left to right, in a rounded rect of size.
QIcon colormapIcon(const Colormap& colormap, bool reversed, const QSize& size);

/// The legend and Color panel edit the same field settings.
class ColorControl : public QWidget {
  Q_OBJECT

public:
  enum class Bound { Lower, Upper };
  Q_ENUM(Bound)
  enum class ValueFormat { Rounded, Exact };
  Q_ENUM(ValueFormat)

signals:
  void clipRangeChanged(double lower, double upper);
  void clipValueFormatChanged(ColorControl::Bound bound, ColorControl::ValueFormat format);
  void colormapChosen(const QString& id, bool reversed);
  void paletteChosen(const QString& id);

  /// entry indexes the categories as listed. std::nullopt restores the default.
  void categoryColorChanged(int entry, const std::optional<QColor>& color);

protected:
  using QWidget::QWidget;

  void showCategoryMenu(int entry, const QPoint& globalPos);

  std::vector<LegendEntry> catEntries_;
  std::vector<PaletteOption> palettes_; // empty in the panel, which has its own palette tiles
  QString currentPalette_;
};
