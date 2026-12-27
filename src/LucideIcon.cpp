#include "LucideIcon.h"

#include "OverlayStyle.h"

#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace {

enum class Arc { Short, Long };

struct Segment {
  double x = 0;
  double y = 0;
  double radius = 0; // Zero draws a line. Positive arcs go clockwise, negative counterclockwise.
  Arc span = Arc::Short;
  double vertical = 0; // Ellipses only.
};

void appendArc(QPainterPath& path, QPointF from, const Segment& end) {
  double rx = std::abs(end.radius);
  double ry = end.vertical != 0 ? end.vertical : rx;
  const bool clockwise = end.radius > 0;

  // Convert Lucide endpoints to Qt center angles (SVG 1.1 F.6.5 and F.6.6).
  const double dx = (from.x() - end.x) / 2;
  const double dy = (from.y() - end.y) / 2;
  const double scale = std::sqrt(std::max(1.0, dx * dx / (rx * rx) + dy * dy / (ry * ry)));
  rx *= scale;
  ry *= scale;
  const double side = (end.span == Arc::Long) == clockwise ? -1 : 1;
  const double distance = rx * rx * dy * dy + ry * ry * dx * dx;
  const double offset = side * std::sqrt(std::max(0.0, (rx * rx * ry * ry - distance) / distance));
  const double cx = offset * rx * dy / ry;
  const double cy = -offset * ry * dx / rx;
  const QPointF center((from.x() + end.x) / 2 + cx, (from.y() + end.y) / 2 + cy);
  const double start = qRadiansToDegrees(std::atan2((cy - dy) / ry, (dx - cx) / rx));
  const double stop = qRadiansToDegrees(std::atan2((cy + dy) / ry, (-dx - cx) / rx));
  double span = stop - start;
  if ((span > 0) == clockwise) {
    span += clockwise ? -360 : 360;
  }

  const QRectF bounds(-rx, -ry, 2 * rx, 2 * ry);
  QPainterPath arc;
  arc.arcMoveTo(bounds, start);
  arc.arcTo(bounds, start, span);
  // arcTo adds a tiny connecting line at a rounded endpoint, breaking round joins.
  for (int i = 1; i + 2 < arc.elementCount(); ++i) {
    if (arc.elementAt(i).type == QPainterPath::CurveToElement) {
      path.cubicTo(
          center + arc.elementAt(i), center + arc.elementAt(i + 1), center + arc.elementAt(i + 2));
      i += 2;
    }
  }
}

} // namespace

// Absolute endpoints from lucide-static 1.70.0.
QPainterPath lucidePath(Lucide icon) {
  QPainterPath path;
  const auto add = [&path](QPointF from, std::initializer_list<Segment> segments) {
    path.moveTo(from);
    for (const Segment& end : segments) {
      if (end.radius == 0) {
        path.lineTo(end.x, end.y);
      } else {
        appendArc(path, from, end);
      }
      from = {end.x, end.y};
    }
  };

  switch (icon) {
  case Lucide::ChevronLeft:
    add({15, 18}, {{9, 12}, {15, 6}});
    break;
  case Lucide::ChevronRight:
    add({9, 18}, {{15, 12}, {9, 6}});
    break;
  case Lucide::ChevronDown:
    add({6, 9}, {{12, 15}, {18, 9}});
    break;
  case Lucide::Check:
    add({20, 6}, {{9, 17}, {4, 12}});
    break;
  case Lucide::Search:
    add({21, 21}, {{16.66, 16.66}});
    path.addEllipse(QPointF(11, 11), 8, 8);
    break;
  case Lucide::Eye:
    add({2.062, 12.348},
        {{2.062, 11.652, 1}, {21.938, 11.652, 10.75}, {21.938, 12.348, 1}, {2.062, 12.348, 10.75}});
    path.addEllipse(QPointF(12, 12), 3, 3);
    break;
  case Lucide::EyeOff:
    add({10.733, 5.076}, {{21.938, 11.651, 10.744}, {21.938, 12.347, 1}, {20.494, 14.837, 10.747}});
    add({14.084, 14.158}, {{9.842, 9.916, 3}});
    add({17.479, 17.499}, {{2.062, 12.348, 10.75}, {2.062, 11.652, 1}, {6.508, 6.509, 10.75}});
    add({2, 2}, {{22, 22}});
    break;
  case Lucide::Layers:
    add({12.83, 2.18},
        {{11.17, 2.18, -2},
         {2.6, 6.08},
         {2.6, 7.91, -1},
         {11.18, 11.82},
         {12.84, 11.82, -2},
         {21.42, 7.92},
         {21.42, 6.09, -1}});
    path.closeSubpath();
    for (const double y : {12.0, 17.0}) {
      add({2, y},
          {{2.58, y + 0.91, -1},
           {11.18, y + 4.82},
           {12.83, y + 4.82, -2},
           {21.41, y + 0.92},
           {22, y, -1}});
    }
    break;
  case Lucide::Palette:
    add({12, 22},
        {{12, 2, 10},
         {22, 11, 10, Arc::Short, 9},
         {17, 16, 5},
         {14.75, 16},
         {13.35, 18.8, -1.75},
         {13.65, 19.2},
         {12.25, 22, 1.75}});
    path.closeSubpath();
    for (const QPointF center :
         {QPointF(13.5, 6.5), QPointF(17.5, 10.5), QPointF(6.5, 12.5), QPointF(8.5, 7.5)}) {
      path.addEllipse(center, 0.5, 0.5);
    }
    break;
  case Lucide::Box:
    add({21, 8},
        {{20, 6.27, -2},
         {13, 2.27},
         {11, 2.27, -2},
         {4, 6.27},
         {3, 8, -2},
         {3, 16},
         {4, 17.73, -2},
         {11, 21.73},
         {13, 21.73, -2},
         {20, 17.73},
         {21, 16, -2}});
    path.closeSubpath();
    add({3.3, 7}, {{12, 12}, {20.7, 7}});
    add({12, 22}, {{12, 12}});
    break;
  case Lucide::Grid3x3:
    path.addRoundedRect(3, 3, 18, 18, 2, 2);
    add({3, 9}, {{21, 9}});
    add({3, 15}, {{21, 15}});
    add({9, 3}, {{9, 21}});
    add({15, 3}, {{15, 21}});
    break;
  case Lucide::LayoutGrid:
  case Lucide::LayoutPanelLeft:
    if (icon == Lucide::LayoutGrid) {
      path.addRoundedRect(3, 3, 7, 7, 1, 1);
      path.addRoundedRect(3, 14, 7, 7, 1, 1);
    } else {
      path.addRoundedRect(3, 3, 7, 18, 1, 1);
    }
    path.addRoundedRect(14, 3, 7, 7, 1, 1);
    path.addRoundedRect(14, 14, 7, 7, 1, 1);
    break;
  case Lucide::Maximize2:
    add({15, 3}, {{21, 3}, {21, 9}});
    add({21, 3}, {{14, 10}});
    add({3, 21}, {{10, 14}});
    add({9, 21}, {{3, 21}, {3, 15}});
    break;
  case Lucide::Minimize2:
    add({14, 10}, {{21, 3}});
    add({20, 10}, {{14, 10}, {14, 4}});
    add({3, 21}, {{10, 14}});
    add({4, 14}, {{10, 14}, {10, 20}});
    break;
  case Lucide::Globe:
    path.addEllipse(QPointF(12, 12), 10, 10);
    add({12, 2}, {{12, 22, -14.5}, {12, 2, -14.5}});
    add({2, 12}, {{22, 12}});
    break;
  case Lucide::ScanEye:
    add({3, 7}, {{3, 5}, {5, 3, 2}, {7, 3}});
    add({17, 3}, {{19, 3}, {21, 5, 2}, {21, 7}});
    add({21, 17}, {{21, 19}, {19, 21, 2}, {17, 21}});
    add({7, 21}, {{5, 21}, {3, 19, 2}, {3, 17}});
    path.addEllipse(QPointF(12, 12), 1, 1);
    add({18.944, 12.33},
        {{18.944, 11.67, -1}, {5.056, 11.67, -7.5}, {5.056, 12.33, -1}, {18.944, 12.33, -7.5}});
    break;
  case Lucide::Gem:
    add({10.5, 3}, {{8, 9}, {12, 22}, {16, 9}, {13.5, 3}});
    add({17, 3},
        {{18.6, 3.8, 2},
         {21.6, 7.8},
         {21.613, 10.182, 2},
         {13.623, 21.168},
         {10.376, 21.168, 2},
         {2.386, 10.182},
         {2.4, 7.8, 2},
         {5.398, 3.803},
         {7, 3, 2}});
    path.closeSubpath();
    add({2, 9}, {{22, 9}});
    break;
  case Lucide::Crosshair:
    path.addEllipse(QPointF(12, 12), 10, 10);
    add({22, 12}, {{18, 12}});
    add({6, 12}, {{2, 12}});
    add({12, 6}, {{12, 2}});
    add({12, 22}, {{12, 18}});
    break;
  case Lucide::Brush:
    add({11, 10}, {{14, 13}});
    add({6.5, 21}, {{3, 17.5, -3.5, Arc::Long}, {2.292, 19.292, 2.62}, {3, 21, -1}});
    path.closeSubpath();
    add({9.969, 17.031}, {{21.378, 5.624}, {18.376, 2.622, -1}, {6.967, 14.031}});
    break;
  case Lucide::Rotate3d:
    add({15.194, 13.707}, {{19.008, 15.567}, {17.148, 19.381}});
    add({16.47214, 7.52786}, {{13, 21.79796, -5, Arc::Long, 10}});
    add({21.79796, 11}, {{19, 15.57071, -10, Arc::Long, 5}});
    break;
  case Lucide::Eraser:
    add({21, 21},
        {{8, 21},
         {6.58, 20.413, 2},
         {2.586, 16.414},
         {2.586, 13.586, 2},
         {12.586, 3.586},
         {15.415, 3.586, 2},
         {21.414, 9.586},
         {21.414, 12.414, 2},
         {12.834, 21}});
    add({5.082, 11.09}, {{13.91, 19.918}});
    break;
  case Lucide::Undo2:
    add({9, 14}, {{4, 9}, {9, 4}});
    add({4, 9}, {{14.5, 9}, {20, 14.5, 5.5}, {14.5, 20, 5.5}, {11, 20}});
    break;
  case Lucide::Save:
    add({15.2, 3},
        {{16.6, 3.6, 2},
         {20.4, 7.4},
         {21, 8.8, 2},
         {21, 19},
         {19, 21, 2},
         {5, 21},
         {3, 19, 2},
         {3, 5},
         {5, 3, 2}});
    path.closeSubpath();
    add({17, 21}, {{17, 14}, {16, 13, -1}, {8, 13}, {7, 14, -1}, {7, 21}});
    add({7, 3}, {{7, 7}, {8, 8, -1}, {15, 8}});
    break;
  case Lucide::X:
    add({18, 6}, {{6, 18}});
    add({6, 6}, {{18, 18}});
    break;
  case Lucide::Wind:
    add({12.8, 19.6}, {{14, 16, -2, Arc::Long}, {2, 16}});
    add({17.5, 8}, {{19.5, 12, 2.5, Arc::Long}, {2, 12}});
    add({9.8, 4.4}, {{11, 8, 2, Arc::Long}, {2, 8}});
    break;
  case Lucide::RotateCcw:
    add({3, 12}, {{12, 3, -9, Arc::Long}, {5.26, 5.74, -9.75}, {3, 8}});
    add({3, 3}, {{3, 8}, {8, 8}});
    break;
  case Lucide::MonitorDown:
    path.addRoundedRect(QRectF(2, 3, 20, 14), 2, 2);
    add({12, 6}, {{12, 14}});
    add({8.5, 10.5}, {{12, 14}, {15.5, 10.5}});
    add({12, 17}, {{12, 21}});
    add({8, 21}, {{16, 21}});
    break;
  case Lucide::Camera:
    add({13.997, 4},
        {{15.757, 5.05, 2},
         {16.243, 5.95},
         {18.003, 7, -2},
         {20, 7},
         {22, 9, 2},
         {22, 18},
         {20, 20, 2},
         {4, 20},
         {2, 18, 2},
         {2, 9},
         {4, 7, 2},
         {5.997, 7},
         {7.756, 5.952, -2},
         {8.245, 5.048},
         {10.004, 4, 2}});
    path.closeSubpath();
    path.addEllipse(QPointF(12, 13), 3, 3);
    break;
  case Lucide::Play:
    add({5, 5},
        {{8.008, 3.272, 2}, {20.005, 10.27}, {20.008, 13.728, 2}, {8.008, 20.728}, {5, 19, 2}});
    path.closeSubpath();
    break;
  case Lucide::Pause:
    path.addRoundedRect(14, 3, 5, 18, 1, 1);
    path.addRoundedRect(5, 3, 5, 18, 1, 1);
    break;
  case Lucide::ChevronFirst:
    add({17, 18}, {{11, 12}, {17, 6}});
    add({7, 6}, {{7, 18}});
    break;
  case Lucide::ChevronLast:
    add({7, 18}, {{13, 12}, {7, 6}});
    add({17, 6}, {{17, 18}});
    break;
  case Lucide::Repeat:
    add({17, 2}, {{21, 6}, {17, 10}});
    add({3, 11}, {{3, 10}, {7, 6, 4}, {21, 6}});
    add({7, 22}, {{3, 18}, {7, 14}});
    add({21, 13}, {{21, 14}, {17, 18, 4}, {3, 18}});
    break;
  }
  return path;
}

namespace {

enum class Paint { Stroke, Fill };

void addPixmaps(QIcon& icon,
                const QPainterPath& path,
                int size,
                const QColor& color,
                QIcon::Mode mode,
                QIcon::State state,
                Paint paint) {
  // One pixmap per display scale, each drawn at its exact pixel size so the
  // strokes are never resampled.
  for (const int scale : {1, 2, 3}) {
    const int pixels = size * scale;
    QPixmap pixmap(pixels, pixels);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.scale(pixels / 24.0, pixels / 24.0);
    if (paint == Paint::Fill) {
      painter.fillPath(path, color);
    } else {
      painter.strokePath(path, QPen(color, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    }
    painter.end();
    icon.addPixmap(pixmap, mode, state);
  }
}

} // namespace

QIcon lucideIcon(Lucide icon, int size) {
  const QPainterPath path = lucidePath(icon);
  QIcon result;
  addPixmaps(result, path, size, overlay::kIcon, QIcon::Normal, QIcon::Off, Paint::Stroke);
  addPixmaps(result, path, size, overlay::kIconChecked, QIcon::Normal, QIcon::On, Paint::Stroke);
  addPixmaps(
      result, path, size, overlay::kIconDisabled, QIcon::Disabled, QIcon::Off, Paint::Stroke);
  addPixmaps(result, path, size, overlay::kIconDisabled, QIcon::Disabled, QIcon::On, Paint::Stroke);
  return result;
}

QIcon lucideIcon(Lucide icon, int size, const QColor& color) {
  QIcon result;
  addPixmaps(result, lucidePath(icon), size, color, QIcon::Normal, QIcon::Off, Paint::Stroke);
  return result;
}

QIcon lucideSolidIcon(Lucide icon, int size, const QColor& color) {
  QIcon result;
  addPixmaps(result, lucidePath(icon), size, color, QIcon::Normal, QIcon::Off, Paint::Fill);
  return result;
}
