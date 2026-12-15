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

  /// entry indexes the categories in ascending value order. std::nullopt restores the default.
  void categoryColorChanged(int entry, const std::optional<QColor>& color);

protected:
  using QWidget::QWidget;

  void showCategoryMenu(int entry, const QPoint& globalPos);

  std::vector<std::pair<QString, QColor>> catEntries_;
  std::vector<PaletteOption> palettes_; // empty in the panel, which has its own palette tiles
  QString currentPalette_;
};
