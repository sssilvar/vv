#include "BrushBar.h"

#include "LucideIcon.h"
#include "Menu.h"
#include "OverlayStyle.h"

#include <QAbstractButton>
#include <QAction>
#include <QButtonGroup>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QSignalBlocker>
#include <QSlider>
#include <QToolButton>
#include <algorithm>

namespace {

constexpr int kPadding = 8;
constexpr int kGroupSpacing = 6; // on each side of a separator
constexpr int kRowSpacing = 6;
constexpr int kIconSize = 18;
constexpr int kButtonSize = 32;
constexpr int kSliderWidth = 84;

struct ToolSegment {
  AnnotationTool tool;
  Lucide icon;
  const char* name;
  const char* toolTip;
};

constexpr ToolSegment kToolSegments[] = {
    {AnnotationTool::Rotate, Lucide::Rotate3d, "Rotate", "Rotate the view"},
    {AnnotationTool::Paint, Lucide::Brush, "Paint", "Paint (hold A or J)"},
    {AnnotationTool::Erase, Lucide::Eraser, "Erase", "Erase (hold E or K, or right-drag)"},
};

// A row of controls that wraps as one unit.
QWidget* makeGroup(QWidget* parent, int spacing) {
  auto* group = new QWidget(parent);
  auto* row = new QHBoxLayout(group);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(spacing);
  return group;
}

QToolButton* button(QWidget* group, const QString& name, const QString& tip) {
  auto* item = new QToolButton(group);
  item->setText(name);
  item->setAccessibleName(name);
  item->setToolTip(tip);
  item->setFocusPolicy(Qt::NoFocus);
  item->setFixedHeight(kButtonSize);
  item->setIconSize(QSize(kIconSize, kIconSize));
  group->layout()->addWidget(item);
  return item;
}

// A dot size wide at one end of the brush slider.
QLabel* brushDot(QWidget* parent, int size) {
  auto* dot = new QLabel(parent);
  dot->setFixedSize(size, size);
  dot->setStyleSheet(QStringLiteral("background: %1; border-radius: %2px;")
                         .arg(overlay::css(overlay::kIcon))
                         .arg(size / 2));
  return dot;
}

} // namespace

BrushBar::BrushBar(QAction* undo, QAction* save, QAction* saveAs, QWidget* viewport)
    : QWidget(viewport) {
  overlay::setupOverlay(this, QStringLiteral("annotationBar"));
  setStyleSheet(overlay::panelStyleSheet(objectName()) +
                QStringLiteral("QToolButton { font-size: 12px; padding: 0 6px; }"
                               "QToolButton#panelSegment { padding: 3px 8px; }"
                               "QToolButton:disabled { color: %1; }"
                               "QToolButton[comparing=\"true\"] { background: %4; }"
                               "QLabel#rings { font-size: 12px; color: %2; }"
                               "QFrame#annotationSeparator { background: %3; }")
                    .arg(overlay::css(overlay::kIconDisabled),
                         overlay::css(overlay::kText),
                         overlay::css(overlay::kSurfaceBorder),
                         overlay::css(overlay::kSelected)));

  QWidget* title = makeGroup(this, 6);
  auto* name = new QLabel(QStringLiteral("Annotate"), title);
  name->setObjectName("panelTitle");
  title->layout()->addWidget(name);
  target_ = new QLabel(title);
  target_->setTextFormat(Qt::PlainText);
  title->layout()->addWidget(target_);

  tools_ = new QButtonGroup(this);
  QWidget* tools = overlay::segmentedControl(this,
                                             tools_,
                                             {{static_cast<int>(AnnotationTool::Rotate), {}, {}},
                                              {static_cast<int>(AnnotationTool::Paint), {}, {}},
                                              {static_cast<int>(AnnotationTool::Erase), {}, {}}});
  for (const ToolSegment& segment : kToolSegments) {
    QAbstractButton* button = tools_->button(static_cast<int>(segment.tool));
    button->setIcon(lucideIcon(segment.icon, kIconSize));
    button->setIconSize(QSize(kIconSize, kIconSize));
    button->setAccessibleName(QString::fromUtf8(segment.name));
    button->setToolTip(QString::fromUtf8(segment.toolTip));
  }
  connect(tools_, &QButtonGroup::idClicked, this, [this](int id) {
    setTool(static_cast<AnnotationTool>(id));
    emit toolChanged();
  });
  setTool(chosen_);

  QWidget* brush = makeGroup(this, 8);
  brush->layout()->addWidget(brushDot(brush, 6));
  slider_ = new QSlider(Qt::Horizontal, brush);
  slider_->setRange(0, kMaxRings);
  slider_->setFixedWidth(kSliderWidth);
  slider_->setFocusPolicy(Qt::NoFocus);
  slider_->setAccessibleName(QStringLiteral("Brush size"));
  slider_->setToolTip(QStringLiteral("Rings of neighboring cells (+ or −)"));
  brush->layout()->addWidget(slider_);
  brush->layout()->addWidget(brushDot(brush, 14));
  reading_ = new QLabel(brush);
  reading_->setObjectName("rings");
  reading_->ensurePolished();
  reading_->setMinimumWidth(
      reading_->fontMetrics().horizontalAdvance(QStringLiteral("%1 rings").arg(kMaxRings)) + 6);
  brush->layout()->addWidget(reading_);
  connect(slider_, &QSlider::valueChanged, this, [this](int rings) {
    setRings(rings);
    emit ringsChosen(rings);
  });
  setRings(slider_->value());
  QWidget* compare = makeGroup(this, 4);
  compare_ = button(compare, "Compare", "Choose fields (F) or cycle comparisons (T)");
  compare_->setIcon(lucideIcon(Lucide::LayoutPanelLeft, kIconSize));
  connect(compare_, &QToolButton::clicked, this, &BrushBar::compareRequested);

  QWidget* actions = makeGroup(this, 4);
  undo->setIcon(lucideIcon(Lucide::Undo2, kIconSize));
  save->setIcon(lucideIcon(Lucide::Save, kIconSize));
  for (QAction* action : {undo, save, saveAs}) {
    auto* item = button(actions, action->text(), {});
    action->setIconText(action->text());
    item->setDefaultAction(action);
    item->setToolTip(QStringLiteral("%1 (%2)").arg(
        action->text(), action->shortcut().toString(QKeySequence::NativeText)));
    if (action == save)
      saveButton_ = item;
    if (action == undo)
      item->setFixedWidth(kButtonSize);
    else
      item->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  }
  auto* close = button(actions, "End annotation", "End annotation (Esc)");
  close->setIcon(lucideIcon(Lucide::X, kIconSize));
  close->setFixedWidth(kButtonSize);
  connect(close, &QToolButton::clicked, this, &BrushBar::leaveRequested);

  groups_ = {title, tools, brush, compare, actions};
  for (auto& separator : separators_) {
    separator = new QFrame(this);
    separator->setObjectName("annotationSeparator");
    separator->setFixedSize(1, 22);
  }
  viewport->installEventFilter(this);
}

void BrushBar::setRings(int rings) {
  const QSignalBlocker block(slider_);
  slider_->setValue(rings);
  reading_->setText(rings == 1 ? QStringLiteral("1 ring") : QStringLiteral("%1 rings").arg(rings));
}

void BrushBar::setTarget(const QString& field, bool canCompare, bool comparing) {
  target_->ensurePolished();
  target_->setText(target_->fontMetrics().elidedText(field, Qt::ElideMiddle, 126));
  target_->setToolTip(field);
  compare_->setEnabled(canCompare);
  overlay::setStyleFlag(compare_, "comparing", comparing);
}

void BrushBar::setTool(AnnotationTool choice) {
  chosen_ = choice;
  held_ = 0;
  tools_->button(static_cast<int>(choice))->setChecked(true);
}

AnnotationTool BrushBar::tool(Qt::MouseButton button) const {
  // A held tool wins over the right-button erase shortcut.
  if (held_)
    return held_ == Qt::Key_A || held_ == Qt::Key_J ? AnnotationTool::Paint : AnnotationTool::Erase;
  return chosen_ == AnnotationTool::Paint && button == Qt::RightButton ? AnnotationTool::Erase
                                                                       : chosen_;
}

void BrushBar::hold(int key) {
  held_ = key;
  tools_->button(static_cast<int>(tool()))->setChecked(true);
  emit toolChanged();
}

// Only the viewport gets the holds. Editors and search fields keep their own keys.
bool BrushBar::eventFilter(QObject*, QEvent* event) {
  if (event->type() == QEvent::FocusOut && held_)
    hold(0);
  if (isHidden() || (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease))
    return false;
  const auto* key = static_cast<QKeyEvent*>(event);
  const int code = key->key();
  if (event->type() == QEvent::KeyRelease) {
    if (held_ != code)
      return false;
    if (!key->isAutoRepeat())
      hold(0);
    return true;
  }
  if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
    return false;
  if (code >= Qt::Key_1 && code <= Qt::Key_9) {
    if (!key->isAutoRepeat())
      emit digitPressed(code - Qt::Key_0);
    return true;
  }
  if (code != Qt::Key_A && code != Qt::Key_J && code != Qt::Key_E && code != Qt::Key_K)
    return false;
  if (!key->isAutoRepeat())
    hold(code);
  return true;
}

QRect BrushBar::compareAnchor() const {
  QRect anchor = globalRect(compare_);
  anchor.moveBottom(globalRect(this).bottom());
  return anchor;
}

QSize BrushBar::fitWidth(int maxWidth) {
  // Keep the tool groups intact. Lay out only the groups, leaving Qt to size their contents.
  constexpr int left = kPadding + 4;
  constexpr int gap = 2 * kGroupSpacing + 1;
  int fullWidth = left + kPadding + static_cast<int>(separators_.size()) * gap;
  int rowHeight = kButtonSize;
  for (auto* item : {compare_, saveButton_})
    item->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  for (auto* group : groups_) {
    const QSize size = group->sizeHint();
    fullWidth += size.width();
    rowHeight = std::max(rowHeight, size.height());
  }
  if (fullWidth > maxWidth) {
    compare_->setToolButtonStyle(Qt::ToolButtonIconOnly);
    saveButton_->setToolButtonStyle(Qt::ToolButtonIconOnly);
  }

  int x = left;
  int y = kPadding;
  int width = 0;
  for (size_t i = 0; i < groups_.size(); ++i) {
    auto* group = groups_[i];
    const int w = group->sizeHint().width();
    if (i > 0) {
      auto* line = separators_[i - 1];
      const bool fits = x + gap + w + kPadding <= maxWidth;
      line->setVisible(fits);
      if (fits) {
        line->move(x + kGroupSpacing, y + (rowHeight - line->height()) / 2);
        x += gap;
      } else {
        x = left;
        y += rowHeight + kRowSpacing;
      }
    }
    group->setGeometry(x, y, w, rowHeight);
    x += w;
    width = std::max(width, x);
  }
  return {width + kPadding, y + rowHeight + kPadding};
}
