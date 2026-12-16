#include "ColorControl.h"

#include "Menu.h"
#include "OverlayStyle.h"

#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStyle>
#include <QToolButton>

namespace {

constexpr int kSwatchColumns = 10;
constexpr std::array<QRgb, kSwatchColumns> kVividSwatches = {
    0xFF0000,
    0xFF8000,
    0xFFFF00,
    0x80FF00,
    0x00C000,
    0x00FFFF,
    0x0080FF,
    0x0000FF,
    0x8000FF,
    0xFF00FF,
};

} // namespace

QString colormapGroupName(ColormapGroup group) {
  switch (group) {
  case ColormapGroup::Sequential:
    return QStringLiteral("Sequential");
  case ColormapGroup::Diverging:
    return QStringLiteral("Diverging");
  case ColormapGroup::Cyclic:
    return QStringLiteral("Cyclic");
  }
  return {};
}

QIcon colormapIcon(const Colormap& colormap, bool reversed, const QSize& size) {
  constexpr int kStops = 32;
  QIcon icon;
  for (const int scale : {1, 2, 3}) {
    QPixmap pixmap(size * scale);
    pixmap.fill(Qt::transparent);
    QLinearGradient gradient(0.0, 0.0, pixmap.width(), 0.0);
    for (int i = 0; i <= kStops; ++i) {
      const double t = static_cast<double>(i) / kStops;
      gradient.setColorAt(t, overlay::toQColor(sampleColormap(colormap, t, reversed)));
    }
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(gradient);
    painter.drawRoundedRect(QRectF(pixmap.rect()), 3.0 * scale, 3.0 * scale);
    painter.end();
    icon.addPixmap(pixmap);
  }
  return icon;
}

QIcon paletteIcon(const std::vector<QColor>& colors, const QSize& size) {
  QIcon icon;
  if (colors.empty()) {
    return icon;
  }
  for (const int scale : {1, 2, 3}) {
    QPixmap pixmap(size * scale);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(pixmap.rect()), 3.0 * scale, 3.0 * scale);
    painter.setClipPath(clip);
    const double width = static_cast<double>(pixmap.width()) / static_cast<double>(colors.size());
    for (size_t i = 0; i < colors.size(); ++i) {
      // Each band reaches the next one's start, so no seam shows between them.
      painter.fillRect(QRectF(static_cast<double>(i) * width, 0.0, width + 1.0, pixmap.height()),
                       colors[i]);
    }
    painter.end();
    icon.addPixmap(pixmap);
  }
  return icon;
}

void ColorControl::showCategoryMenu(int entry, const QPoint& globalPos) {
  const auto index = static_cast<size_t>(entry);
  if (index >= catEntries_.size()) {
    return;
  }
  const QColor current = catEntries_[index].color;
  Menu* menu = Menu::of(this);
  const auto pick = [this, menu, entry](const QColor& color) {
    menu->dismiss();
    emit categoryColorChanged(entry, color);
  };
  auto* panel = new QWidget;
  panel->setStyleSheet(
      QStringLiteral("QLabel { color: %1; }"
                     "QToolButton { border: 2px solid #4A4A4A; border-radius: 4px; }"
                     "QToolButton:hover { border-color: #B0B0B0; }"
                     "QToolButton:checked { border-color: white; }"
                     "QLineEdit { background: %2; color: %3; border: 1px solid %4;"
                     "  border-radius: 6px; padding: 4px 8px; selection-background-color: %5; }"
                     "QLineEdit:focus { border-color: %5; }"
                     "QLineEdit[invalid=\"true\"] { border-color: %6; }")
          .arg(overlay::css(overlay::kTextSecondary),
               overlay::css(overlay::kHover),
               overlay::css(overlay::kText),
               overlay::css(overlay::kSurfaceBorder),
               overlay::css(overlay::kAccent),
               overlay::css(overlay::kError)));
  auto* grid = new QGridLayout(panel);
  grid->setContentsMargins(6, 4, 6, 6);
  grid->setSpacing(6);
  auto* heading = new QLabel(QStringLiteral("Color for ") + catEntries_[index].text(), panel);
  heading->setAlignment(Qt::AlignHCenter);
  grid->addWidget(heading, 0, 0, 1, kSwatchColumns);
  const auto addSwatch = [&](int row, int column, const QColor& color) {
    auto* swatch = new QToolButton(panel);
    swatch->setCheckable(true);
    swatch->setChecked(color == current);
    swatch->setFixedSize(22, 22);
    swatch->setFocusPolicy(Qt::NoFocus);
    swatch->setToolTip(color.name());
    swatch->setStyleSheet(QStringLiteral("QToolButton { background: %1; }").arg(color.name()));
    QObject::connect(swatch, &QToolButton::clicked, this, [pick, color]() { pick(color); });
    grid->addWidget(swatch, row + 1, column);
  };
  const auto& tab20 = findCategoryPalette("tab20")->colors;
  for (int column = 0; column < kSwatchColumns; ++column) {
    const auto pair = static_cast<size_t>(2 * column);
    addSwatch(0, column, overlay::toQColor(tab20[pair]));
    addSwatch(1, column, overlay::toQColor(tab20[pair + 1]));
    addSwatch(2, column, QColor(kVividSwatches[static_cast<size_t>(column)]));
    const double grey = 1.0 - column / (kSwatchColumns - 1.0);
    addSwatch(3, column, overlay::toQColor({grey, grey, grey}));
  }
  // Any other color, typed: Return takes it, and the field says when it is not one.
  auto* hex = new QLineEdit(current.name().toUpper(), panel);
  hex->setAccessibleName(QStringLiteral("Hex color"));
  hex->setToolTip(QStringLiteral("A hex color, like #4E79A7"));
  QObject::connect(hex, &QLineEdit::returnPressed, this, [pick, hex]() {
    const QString text = hex->text().trimmed();
    const QColor color(text.startsWith('#') ? text : '#' + text);
    if (color.isValid()) {
      pick(color);
      return;
    }
    hex->setProperty("invalid", true);
    hex->style()->polish(hex);
  });
  grid->addWidget(hex, 5, 0, 1, kSwatchColumns);

  SearchItem reset;
  reset.text = QStringLiteral("Reset to default");
  std::vector<MenuItem> items{
      {reset, [this, entry]() { emit categoryColorChanged(entry, std::nullopt); }}};
  for (const PaletteOption& palette : palettes_) {
    SearchItem row;
    row.text = palette.label;
    row.toolTip = palette.detail;
    row.group = QStringLiteral("Palette");
    row.icon = paletteIcon(palette.colors, QSize(16, 16));
    row.current = palette.id == currentPalette_;
    items.push_back({row, [this, id = palette.id]() { emit paletteChosen(id); }});
  }
  menu->openAt(globalPos, std::move(items), {}, panel);
}
