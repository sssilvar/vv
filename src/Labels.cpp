#include "Labels.h"

#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>
#include <vtkDataArray.h>
#include <vtkDataSet.h>
#include <vtkIdList.h>
#include <vtkNew.h>

QString labelText(const Label& label) {
  const QString value = QString::fromStdString(categoryText(label.value));
  return label.name.empty() ? value : value + QLatin1Char(' ') + QString::fromStdString(label.name);
}

QString labelName(const Label& label) {
  return label.name.empty() ? QString::fromStdString(categoryText(label.value))
                            : QString::fromStdString(label.name);
}

std::optional<Label> parseLabel(const QString& text, const ScalarAnalysis* analysis) {
  static const QRegularExpression pattern(
      QStringLiteral(R"(^\s*([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)(?:\s+(.*))?$)"));
  const QRegularExpressionMatch match = pattern.match(text);
  bool ok = false;
  const QString token = match.captured(1);
  double value = token.toDouble(&ok);
  if (!match.hasMatch() || !ok || !std::isfinite(value)) {
    return std::nullopt;
  }
  // An existing float's shortest spelling names that exact ID. Never round an arbitrary
  // new value to make it fit, or confuse two neighboring floats.
  if (analysis && analysis->floatValues &&
      std::abs(value) <= static_cast<double>(std::numeric_limits<float>::max())) {
    const double id = static_cast<double>(static_cast<float>(value));
    if (id != value && token.toStdString() == analysis->displayValue(id) &&
        std::any_of(analysis->labels.begin(), analysis->labels.end(), [id](const Label& label) {
          return label.value == id;
        }))
      value = id;
  }
  return Label{value, match.captured(2).trimmed().toStdString()};
}

bool storesValue(vtkDataArray* array, double value) {
  if (!array || !std::isfinite(value)) {
    return false;
  }
  switch (array->GetDataType()) {
  case VTK_DOUBLE:
    return true;
  case VTK_FLOAT: {
    if (std::abs(value) > static_cast<double>(std::numeric_limits<float>::max()))
      return false;
    const float stored = static_cast<float>(value);
    return static_cast<double>(stored) == value;
  }
  default:
    // Tuple reads and undo use doubles. Beyond this range adjacent integers collide.
    return std::abs(value) < 0x1p53 && value == std::floor(value) &&
           value >= array->GetDataTypeMin() && value <= array->GetDataTypeMax();
  }
}

std::vector<vtkIdType> growCells(vtkDataSet* mesh, vtkIdType seed, int rings) {
  // Walk the surface so the brush cannot jump a gap to a nearby sheet.
  if (!mesh || seed < 0 || seed >= mesh->GetNumberOfCells())
    return {};
  std::vector<vtkIdType> cells{seed};
  std::unordered_set<vtkIdType> visited{seed};
  vtkNew<vtkIdList> points;
  vtkNew<vtkIdList> neighbors;
  size_t start = 0;
  for (int ring = 0; ring < rings && start < cells.size(); ++ring) {
    const auto end = cells.size();
    for (; start < end; ++start) {
      mesh->GetCellPoints(cells[start], points);
      for (const auto point : *points) {
        mesh->GetPointCells(point, neighbors);
        for (const auto cell : *neighbors)
          if (visited.insert(cell).second)
            cells.push_back(cell);
      }
    }
  }
  return cells;
}

bool paintLabels(vtkDataSet* mesh,
                 vtkDataArray* array,
                 FieldAssociation association,
                 const std::vector<vtkIdType>& cells,
                 double value,
                 TupleChanges& changes) {
  const auto before = changes.size();
  // A shared point already painted by a neighboring cell is a no-op.
  const auto paint = [&](vtkIdType id) {
    if (id < 0 || id >= array->GetNumberOfTuples())
      return;
    const auto old = array->GetTuple1(id);
    if (old == value || (std::isnan(old) && std::isnan(value)))
      return;
    changes.emplace_back(id, old);
    array->SetTuple1(id, value);
  };
  if (association == FieldAssociation::Point) {
    vtkNew<vtkIdList> points;
    for (const auto cell : cells) {
      mesh->GetCellPoints(cell, points);
      for (const auto point : *points)
        paint(point);
    }
  } else {
    for (const auto cell : cells)
      paint(cell);
  }
  if (changes.size() == before)
    return false;
  array->Modified();
  return true;
}

TupleChanges recode(vtkDataArray* array, double from, double to) {
  TupleChanges changes;
  for (vtkIdType tuple = 0; tuple < array->GetNumberOfTuples(); ++tuple) {
    if (array->GetTuple1(tuple) == from) {
      changes.emplace_back(tuple, from);
      array->SetTuple1(tuple, to);
    }
  }
  if (!changes.empty()) {
    array->Modified();
  }
  return changes;
}

bool strokeReleaseMissed(QEvent::Type type, Qt::MouseButton button, Qt::MouseButtons buttons) {
  // Qt counts the button a press presses among those held.
  return (type == QEvent::MouseMove || type == QEvent::MouseButtonPress) &&
         (buttons & ~Qt::MouseButtons(button)) == Qt::NoButton;
}
