#pragma once

#include <QColor>
#include <QIcon>
#include <QPainterPath>

// Icons from Lucide (https://lucide.dev, ISC license).
enum class Lucide {
  ChevronLeft,
  ChevronRight,
  ChevronDown,
  Check,
  Search,
  Eye,
  EyeOff,
  Layers,
  Palette,
  Box,
  Grid3x3,
  LayoutGrid,
  Globe,
  ScanEye,
  Gem,
  Crosshair,
  Brush,
  Rotate3d,
  Eraser,
  Undo2,
  Save,
  X,
  Wind,
  RotateCcw,
  Camera,
  MonitorDown,
  Play,
  Pause,
  ChevronFirst,
  ChevronLast,
  Repeat,
  LayoutPanelLeft,
  Maximize2,
  Minimize2
};

// The icon's centerline in Lucide's 24x24 box.
QPainterPath lucidePath(Lucide icon);

// The icon at size x size logical pixels, drawn for 1x to 3x displays, with
// distinct colors when enabled, checked and disabled.
QIcon lucideIcon(Lucide icon, int size);

// The icon in one color, which may be translucent.
QIcon lucideIcon(Lucide icon, int size, const QColor& color);

// The icon's outline filled in one color and not stroked, for a glyph on a filled button.
QIcon lucideSolidIcon(Lucide icon, int size, const QColor& color);
