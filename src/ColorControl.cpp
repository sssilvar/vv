#include "ColorControl.h"

#include "OverlayStyle.h"

#include <QActionGroup>
#include <QColorDialog>
#include <QGridLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QToolButton>
#include <QWidgetAction>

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
  // The menu and color dialog run nested event loops, so the entries can change.
  const QColor current = catEntries_[index].second;
  const QString title = QStringLiteral("Color for ") + catEntries_[index].first;
  QMenu menu(this);
  overlay::styleMenu(&menu);
  menu.setStyleSheet(menu.styleSheet() +
                     QStringLiteral("QLabel { color: %1; }"
                                    "QToolButton { border: 2px solid #4A4A4A; border-radius: 4px; }"
                                    "QToolButton:hover { border-color: #B0B0B0; }"
                                    "QToolButton:checked { border-color: white; }")
                         .arg(overlay::css(overlay::kTextSecondary)));

  auto* panel = new QWidget(&menu);
  auto* grid = new QGridLayout(panel);
  grid->setContentsMargins(12, 6, 12, 6);
  grid->setSpacing(6);
  auto* heading = new QLabel(title, panel);
  heading->setAlignment(Qt::AlignHCenter);
  grid->addWidget(heading, 0, 0, 1, kSwatchColumns);

  QColor picked;
  const auto addSwatch = [&](int row, int column, const QColor& color) {
    auto* swatch = new QToolButton(panel);
    swatch->setCheckable(true);
    swatch->setChecked(color == current);
    swatch->setFixedSize(22, 22);
    swatch->setToolTip(color.name());
    swatch->setStyleSheet(QStringLiteral("QToolButton { background: %1; }").arg(color.name()));
    QObject::connect(swatch, &QToolButton::clicked, &menu, [&picked, &menu, color]() {
      picked = color;
      menu.close();
    });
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

  auto* swatches = new QWidgetAction(&menu);
  swatches->setDefaultWidget(panel);
  menu.addAction(swatches);
  menu.addSeparator();
  const QAction* more = menu.addAction(QStringLiteral("More colors…"));
  const QAction* reset = menu.addAction(QStringLiteral("Reset to default"));
  if (!palettes_.empty()) {
    menu.addSeparator();
    QMenu* submenu = menu.addMenu(QStringLiteral("Palette"));
    overlay::styleMenu(submenu);
    auto* choices = new QActionGroup(submenu);
    for (const PaletteOption& palette : palettes_) {
      QAction* action = submenu->addAction(palette.label);
      action->setToolTip(palette.detail);
      action->setCheckable(true);
      choices->addAction(action);
      action->setChecked(palette.id == currentPalette_);
      action->setData(palette.id);
    }
    submenu->setToolTipsVisible(true);
  }
  const QAction* chosen = menu.exec(globalPos);
  if (chosen == more) {
    picked = QColorDialog::getColor(current, this, title);
  }
  if (index >= catEntries_.size()) {
    return;
  }
  if (chosen == reset) {
    emit categoryColorChanged(entry, std::nullopt);
  } else if (chosen && chosen->data().isValid()) {
    emit paletteChosen(chosen->data().toString());
  } else if (picked.isValid()) {
    emit categoryColorChanged(entry, picked);
  }
}
