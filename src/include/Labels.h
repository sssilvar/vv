#pragma once

#include "ScalarVizUtils.h"

#include <QEvent>
#include <QString>
#include <optional>
#include <utility>
#include <vector>
#include <vtkType.h>

class vtkDataArray;
class vtkDataSet;

/// A label as it is typed and listed: "2 LAA", or "2" without a name.
QString labelText(const Label& label);

/// What notices call a label: its name, or its value when it has none.
QString labelName(const Label& label);

/// The label text spells: a number, then a name that may be empty. std::nullopt when it
/// does not start with a number.
std::optional<Label> parseLabel(const QString& text, const ScalarAnalysis* analysis = nullptr);

/// Whether label edits and undo can round-trip this value through the array and a double.
bool storesValue(vtkDataArray* array, double value);

/// The seed cell and its neighbors up to rings shared-vertex steps away.
std::vector<vtkIdType> growCells(vtkDataSet* mesh, vtkIdType seed, int rings);

/// Paint the cells or their points, recording the old values for undo. Returns true on change.
bool paintLabels(vtkDataSet* mesh,
                 vtkDataArray* array,
                 FieldAssociation association,
                 const std::vector<vtkIdType>& cells,
                 double value,
                 TupleChanges& changes);

/// Writes to over every tuple of array that holds from, and returns what changed.
TupleChanges recode(vtkDataArray* array, double from, double to);

/// Whether a pointer event during a stroke shows that the stroke's button came up unseen,
/// as when a card that opened mid-stroke took the release: a move with no button held, or
/// a press with no other button held. A release is not one; it ends the stroke itself once
/// no button is left.
bool strokeReleaseMissed(QEvent::Type type, Qt::MouseButton button, Qt::MouseButtons buttons);
