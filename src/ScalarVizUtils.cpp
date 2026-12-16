#include "ScalarVizUtils.h"

#include "TemporalSource.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <vtkCellData.h>
#include <vtkCellPicker.h>
#include <vtkDataArray.h>
#include <vtkDataSetAttributes.h>
#include <vtkDoubleArray.h>
#include <vtkFieldData.h>
#include <vtkGenericCell.h>
#include <vtkInformation.h>
#include <vtkInformationObjectBaseKey.h>
#include <vtkNamedColors.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkStringArray.h>
#include <vtkType.h>

namespace {

// vtkCellPicker reports a hit on a triangle strip, poly-line or poly-vertex in one of
// its sub-cells, whose vertex order it picks itself; these protected helpers rebuild
// that sub-cell. Never instantiated.
struct PickedSubCell : vtkCellPicker {
  using vtkCellPicker::HasSubCells;
  using vtkCellPicker::SubCellFromCell;
};

// Where an array keeps the table its file attached once mapScalar takes it off.
vtkInformationObjectBaseKey* fileTableKey() {
  // VTK's key manager deletes keys at exit.
  static auto* const key =
      new vtkInformationObjectBaseKey("FILE_LOOKUP_TABLE", "vv", "vtkLookupTable");
  return key;
}

// vv_scalar holds 1 + 0xRRGGBB per painted point and 0 elsewhere (see JsonMeshParser).
constexpr char kPaintedField[] = "vv_scalar";
constexpr std::array<double, 3> kUnpaintedGray = {0.6, 0.6, 0.6};

std::optional<int> paintedHex(double value) {
  if (value >= 1 && value <= 0x1000000 && value == std::floor(value)) {
    return static_cast<int>(value) - 1;
  }
  return std::nullopt;
}

CategoryColors paintedColors(const std::set<double>& values) {
  CategoryColors colors;
  for (const double value : values) {
    if (value == 0.0) {
      colors[value] = kUnpaintedGray;
    } else if (const auto hex = paintedHex(value)) {
      colors[value] = {
          (*hex >> 16 & 0xFF) / 255.0, (*hex >> 8 & 0xFF) / 255.0, (*hex & 0xFF) / 255.0};
    }
  }
  return colors;
}

vtkDataSetAttributes* attributes(vtkDataSet* mesh, FieldAssociation association) {
  return association == FieldAssociation::Cell
             ? static_cast<vtkDataSetAttributes*>(mesh->GetCellData())
             : static_cast<vtkDataSetAttributes*>(mesh->GetPointData());
}

} // namespace

std::vector<vtkDataSet*> rawMeshPointers(const std::vector<vtkSmartPointer<vtkDataSet>>& meshes) {
  return {meshes.begin(), meshes.end()};
}

vtkDataArray*
arrayForAssociation(vtkDataSet* mesh, const std::string& name, FieldAssociation association) {
  return mesh ? attributes(mesh, association)->GetArray(name.c_str()) : nullptr;
}

std::optional<CellPoint>
cellPointAtPick(vtkDataSet* mesh, vtkIdType cellId, int subId, const double pcoords[3]) {
  if (!mesh || cellId < 0 || cellId >= mesh->GetNumberOfCells()) {
    return std::nullopt;
  }
  vtkNew<vtkGenericCell> cell;
  mesh->GetCell(cellId, cell);
  if (PickedSubCell::HasSubCells(cell->GetCellType())) {
    PickedSubCell::SubCellFromCell(cell, subId);
  }
  CellPoint at;
  at.cell = cellId;
  at.weights.resize(static_cast<size_t>(cell->GetNumberOfPoints()));
  if (at.weights.empty()) {
    return std::nullopt;
  }
  // On a degenerate cell, such as a triangle at a mesh's pole, the picker measures
  // the hit along an edge of zero length, which gives NaN. That edge's far vertex
  // sits on the edge's origin, so no weight needs to move along it.
  double finite[3];
  std::transform(pcoords, pcoords + 3, finite, [](double coordinate) {
    return std::isfinite(coordinate) ? coordinate : 0.0;
  });
  double position[3];
  cell->EvaluateLocation(subId, finite, position, at.weights.data());
  at.points.reserve(at.weights.size());
  for (vtkIdType vertex = 0; vertex < cell->GetNumberOfPoints(); ++vertex) {
    at.points.push_back(cell->GetPointId(static_cast<int>(vertex)));
  }
  return at;
}

std::optional<double> fieldValueAt(vtkDataSet* mesh,
                                   const ScalarField& field,
                                   const ScalarAnalysis& analysis,
                                   const CellPoint& at) {
  vtkDataArray* values = arrayForAssociation(mesh, field.name, field.association);
  if (!values || values->GetNumberOfComponents() != 1) {
    return std::nullopt;
  }
  const vtkIdType tuples = values->GetNumberOfTuples();
  if (field.association == FieldAssociation::Cell) {
    if (at.cell < 0 || at.cell >= tuples) {
      return std::nullopt;
    }
    return values->GetComponent(at.cell, 0);
  }
  if (at.points.empty() || at.points.size() != at.weights.size() ||
      std::any_of(at.points.begin(), at.points.end(), [tuples](vtkIdType point) {
        return point < 0 || point >= tuples;
      })) {
    return std::nullopt;
  }
  if (analysis.categorical) {
    const auto heaviest =
        std::distance(at.weights.begin(), std::max_element(at.weights.begin(), at.weights.end()));
    return values->GetComponent(at.points[static_cast<size_t>(heaviest)], 0);
  }
  double value = 0.0;
  for (size_t vertex = 0; vertex < at.points.size(); ++vertex) {
    value += at.weights[vertex] * values->GetComponent(at.points[vertex], 0);
  }
  return value;
}

std::optional<double> fieldValueAtPick(vtkDataSet* mesh,
                                       const std::string& name,
                                       FieldAssociation association,
                                       const ScalarAnalysis& analysis,
                                       vtkIdType cellId,
                                       int subId,
                                       const double pcoords[3]) {
  const std::optional<CellPoint> at = cellPointAtPick(mesh, cellId, subId, pcoords);
  return at ? fieldValueAt(mesh, {name, association}, analysis, *at) : std::nullopt;
}

int readTraceFrames(TemporalSource& source,
                    vtkDataSet* frame,
                    const CellPoint& at,
                    const ScalarField& field,
                    const ScalarAnalysis& analysis,
                    ProbeTrace& trace,
                    std::chrono::steady_clock::duration budget) {
  const auto start = std::chrono::steady_clock::now();
  int count = 0;
  for (std::optional<int> step = trace.next(); step; step = trace.next()) {
    const std::optional<double> value =
        source.readStepInto(*step, frame) ? fieldValueAt(frame, field, analysis, at) : std::nullopt;
    trace.fill(value.value_or(std::numeric_limits<double>::quiet_NaN()));
    ++count;
    if (std::chrono::steady_clock::now() - start >= budget) {
      break;
    }
  }
  return count;
}

bool computeScalarGlobalRange(const std::vector<vtkDataSet*>& meshes,
                              const std::string& scalarName,
                              FieldAssociation association,
                              double outRange[2]) {
  bool foundAny = false;
  double minValue = std::numeric_limits<double>::max();
  double maxValue = std::numeric_limits<double>::lowest();

  for (vtkDataSet* mesh : meshes) {
    auto* arr = arrayForAssociation(mesh, scalarName, association);
    if (!arr) {
      continue;
    }

    double range[2];
    arr->GetFiniteRange(range);
    if (!(range[0] <= range[1]) || !std::isfinite(range[0]) || !std::isfinite(range[1]))
      continue;
    minValue = std::min(minValue, range[0]);
    maxValue = std::max(maxValue, range[1]);
    foundAny = true;
  }

  if (!foundAny) {
    return false;
  }

  outRange[0] = minValue;
  outRange[1] = maxValue;
  return true;
}

std::vector<size_t> computeScalarHistogram(const std::vector<vtkDataSet*>& meshes,
                                           const std::string& scalarName,
                                           FieldAssociation association,
                                           const double range[2],
                                           size_t bins) {
  std::vector<size_t> counts(bins, 0);
  const double span = range[1] - range[0];
  // Bins over an infinite span (an infinite end, or ends more than DBL_MAX apart) have
  // no finite width, and a tiny span overflows the scale: both would give NaN bin
  // positions. A tiny span then counts like an empty one, all in the first bin.
  if (bins == 0 || !std::isfinite(span)) {
    return counts;
  }
  const double inverseWidth = static_cast<double>(bins) / span;
  const double scale = span > 0.0 && std::isfinite(inverseWidth) ? inverseWidth : 0.0;
  for (vtkDataSet* mesh : meshes) {
    vtkDataArray* arr = arrayForAssociation(mesh, scalarName, association);
    if (!arr || arr->GetNumberOfComponents() != 1) {
      continue;
    }
    const vtkIdType n = arr->GetNumberOfTuples();
    for (vtkIdType i = 0; i < n; ++i) {
      const double value = arr->GetComponent(i, 0);
      // Written so NaN fails it too; infinities fail it since the range is finite.
      if (!(value >= range[0] && value <= range[1])) {
        continue;
      }
      ++counts[std::min(static_cast<size_t>((value - range[0]) * scale), bins - 1)];
    }
  }
  return counts;
}

namespace {

constexpr size_t kMaxCategories = 20;

bool detectsCategories(size_t count, bool hasNaN) {
  return (count >= 2 || (count == 1 && hasNaN)) && count <= kMaxCategories;
}

// Stop as soon as the field cannot be categorical. Keep counts for edits rather than
// scanning the whole array again as each digit is typed.
void collectUsage(ScalarAnalysis& result,
                  const std::vector<vtkDataSet*>& meshes,
                  const std::string& name,
                  FieldAssociation association,
                  size_t limit) {
  result.floatValues = true;
  for (vtkDataSet* mesh : meshes) {
    auto* array = arrayForAssociation(mesh, name, association);
    if (!array || array->GetNumberOfComponents() != 1)
      continue;
    result.floatValues = result.floatValues && array->GetDataType() == VTK_FLOAT;
    for (vtkIdType i = 0; i < array->GetNumberOfTuples(); ++i) {
      const double value = array->GetComponent(i, 0);
      if (std::isinf(value))
        continue;
      auto& use = std::isnan(value) ? result.missing : result.usage[value];
      if (mesh == meshes.front())
        ++use.primary;
      else
        use.elsewhere = true;
      if (result.usage.size() > limit)
        return;
    }
  }
}

} // namespace

std::string categoryText(double value) {
  // Dictionary IDs need full precision. Keep whole IDs in decimal even when an exponent
  // would use fewer characters.
  char text[32];
  const auto result =
      std::abs(value) <= 0x1p53 && value == std::trunc(value)
          ? std::to_chars(std::begin(text), std::end(text), value, std::chars_format::fixed, 0)
          : std::to_chars(std::begin(text), std::end(text), value);
  return {text, result.ptr};
}

std::string ScalarAnalysis::displayValue(double value) const {
  if (!floatValues || value == std::trunc(value))
    return categoryText(value);
  char text[32];
  const auto result = std::to_chars(std::begin(text), std::end(text), static_cast<float>(value));
  return {text, result.ptr};
}

std::set<double> ScalarAnalysis::uniqueValues() const {
  std::set<double> values;
  for (const auto& item : usage)
    values.insert(values.end(), item.first);
  return values;
}

void restoreTuples(vtkDataArray* array, const TupleChanges& changes) {
  // Backwards, so a tuple changed twice ends on its first value.
  for (auto change = changes.rbegin(); change != changes.rend(); ++change) {
    if (change->first >= 0 && change->first < array->GetNumberOfTuples()) {
      array->SetTuple1(change->first, change->second);
    }
  }
  array->Modified();
}

bool ScalarAnalysis::adjust(double value, vtkIdType delta) {
  if (std::isinf(value))
    return false;
  const bool nan = std::isnan(value);
  auto& use = nan ? missing : usage[value];
  const bool wasUsed = use.primary > 0;
  use.primary += delta;
  const bool used = use.primary > 0;
  if (!nan && !used && !use.elsewhere)
    usage.erase(value);
  return used != wasUsed;
}

void ScalarAnalysis::readColors(const std::vector<vtkDataSet*>& meshes, const ScalarField& field) {
  if (field.name == kPaintedField) {
    fileColors = paintedColors(uniqueValues());
    return;
  }
  for (vtkDataSet* mesh : meshes) {
    if (auto* table = fileLookupTable(arrayForAssociation(mesh, field.name, field.association))) {
      fileColors = fileCategoryColors(table, uniqueValues());
      return;
    }
  }
}

ScalarAnalysis::Usage ScalarAnalysis::usageOf(double value) const {
  if (std::isnan(value))
    return missing;
  const auto at = usage.find(value);
  return at != usage.end() ? at->second : Usage{};
}

void ScalarAnalysis::keepOrder(std::vector<Label>& updated) const {
  if (std::is_sorted(labels.begin(), labels.end(), Label::byValue))
    std::sort(updated.begin(), updated.end(), Label::byValue);
}

ScalarAnalysis analyzeScalar(const std::vector<vtkDataSet*>& meshes,
                             const std::string& scalarName,
                             FieldAssociation association,
                             std::vector<Label> labels) {
  ScalarAnalysis result;
  if (scalarName.empty() || meshes.empty())
    return result;

  // The detection limit must still allow every explicit label to be painted.
  const bool painted = scalarName == kPaintedField;
  const size_t limit = std::max(labels.size(), painted ? 256 : kMaxCategories);
  collectUsage(result, meshes, scalarName, association, limit);
  const size_t count = result.usage.size();
  const bool emptyText =
      count == 0 && std::any_of(meshes.begin(), meshes.end(), [&](vtkDataSet* mesh) {
        return isTextField(arrayForAssociation(mesh, scalarName, association));
      });
  if (count <= limit &&
      (detectsCategories(count, result.hasNaN()) || painted || !labels.empty() || emptyText)) {
    result.categorical = true;
    const bool ascending = std::is_sorted(labels.begin(), labels.end(), Label::byValue);
    std::set<double> listed;
    for (const Label& label : labels) {
      listed.insert(label.value);
      // A dictionary may contain double IDs even on a float array. Never shorten one
      // into the same spelling as a different ID.
      if (result.floatValues &&
          (std::abs(label.value) > static_cast<double>(std::numeric_limits<float>::max()) ||
           static_cast<double>(static_cast<float>(label.value)) != label.value))
        result.floatValues = false;
    }
    for (const auto& item : result.usage) {
      if (!listed.count(item.first))
        labels.push_back({item.first, {}});
    }
    if (ascending && !listed.empty() && labels.size() > listed.size())
      std::sort(labels.begin(), labels.end(), Label::byValue);
    result.labels = std::move(labels);
    result.readColors(meshes, {scalarName, association});
  } else {
    result.usage.clear();
    if (scalarName.find("phase") != std::string::npos ||
        scalarName.find("Phase") != std::string::npos)
      result.colormap.map = &defaultColormap(ColormapGroup::Cyclic);
  }
  return result;
}

namespace {

std::optional<Label> readLabel(const std::string& entry) {
  const size_t split = entry.find('=');
  std::istringstream number(entry.substr(0, split));
  number.imbue(std::locale::classic());
  double value = 0.0;
  if (!(number >> value) || !number.eof() || !std::isfinite(value))
    return std::nullopt;
  return Label{value, split == std::string::npos ? std::string() : entry.substr(split + 1)};
}

bool dictionary(vtkAbstractArray* array) {
  auto* strings = vtkStringArray::SafeDownCast(array);
  if (!strings || strings->GetNumberOfComponents() != 1)
    return false;
  for (vtkIdType i = 0; i < strings->GetNumberOfValues(); ++i) {
    if (readLabel(strings->GetValue(i)))
      return true;
  }
  return false;
}

// Field data carries the view's common codes. Keep the file's own dictionary on its
// coded array, including an empty marker for a field that had no dictionary.
vtkInformationObjectBaseKey* codedTextKey() {
  static auto* const key = new vtkInformationObjectBaseKey("CODED_TEXT", "vv", "vtkStringArray");
  return key;
}

void setFileDictionary(vtkDataArray* coded, vtkStringArray* dictionary) {
  if (dictionary) {
    coded->GetInformation()->Set(codedTextKey(), dictionary);
  } else {
    vtkNew<vtkStringArray> none;
    coded->GetInformation()->Set(codedTextKey(), none);
  }
}

std::string textValue(const Label& label) {
  return label.name.empty() ? categoryText(label.value) : label.name;
}

// Without metadata, reopening text assigns consecutive IDs in alphabetical order.
bool automaticTextLabels(const ScalarAnalysis& analysis) {
  if (analysis.labels.size() > kMaxCategories)
    return false;
  for (size_t index = 0; index < analysis.labels.size(); ++index) {
    const auto& label = analysis.labels[index];
    if (label.value != static_cast<double>(index) || !analysis.usageOf(label.value).primary ||
        label.name.empty() || (index && analysis.labels[index - 1].name >= label.name))
      return false;
  }
  return true;
}

std::string labelsArrayName(vtkDataSet* mesh, const ScalarField& field) {
  const bool cell = field.association == FieldAssociation::Cell;
  auto* other = attributes(mesh, cell ? FieldAssociation::Point : FieldAssociation::Cell);
  auto* data = mesh->GetFieldData();
  const std::string name = field.name + ".labels";
  const std::string stem = field.name + (cell ? ".cell" : ".point");
  const std::string scoped = stem + ".labels";
  // A dotted field owns its plain key, even if that would be another field's scoped key.
  const bool dotted =
      mesh->GetCellData()->HasArray(stem.c_str()) || mesh->GetPointData()->HasArray(stem.c_str());
  auto* plain = data->GetAbstractArray(name.c_str());
  auto* qualified = data->GetAbstractArray(scoped.c_str());
  const bool shared = other->HasArray(field.name.c_str());
  const bool ownsPlain = (!shared || !cell) && dictionary(plain);
  if (!dotted && (shared || !ownsPlain) && dictionary(qualified))
    return scoped;
  // A point field may have been labelled before annotation added a cell field.
  if (ownsPlain)
    return name;

  // A numbered key cannot be a plain or scoped key. Find it again even after a
  // transform removed the dotted field that made disambiguation necessary.
  std::string alternate;
  for (size_t suffix = 1;; ++suffix) {
    alternate = scoped + "." + std::to_string(suffix);
    auto* existing = data->GetAbstractArray(alternate.c_str());
    if (!existing)
      break;
    if (dictionary(existing))
      return alternate;
  }
  if (!shared && !plain)
    return name;
  if (!dotted && !qualified)
    return scoped;
  return alternate;
}

vtkStringArray*
writeLabels(vtkDataSet* mesh, const ScalarField& field, const std::vector<Label>& labels) {
  const auto key = labelsArrayName(mesh, field);
  if (labels.empty()) {
    mesh->GetFieldData()->RemoveArray(key.c_str());
    return nullptr;
  }
  vtkNew<vtkStringArray> stored;
  stored->SetName(key.c_str());
  for (const Label& label : labels) {
    const std::string value = categoryText(label.value);
    stored->InsertNextValue(label.name.empty() ? value : value + "=" + label.name);
  }
  mesh->GetFieldData()->AddArray(stored);
  return stored.GetPointer();
}

} // namespace

void replaceScalar(vtkDataSet* mesh, const ScalarField& source, const std::string& target) {
  auto* data = attributes(mesh, source.association);
  auto* metadata = mesh->GetFieldData();
  const auto from = labelsArrayName(mesh, source);
  const auto into = labelsArrayName(mesh, {target, source.association});
  if (vtkStringArray::SafeDownCast(metadata->GetAbstractArray(into.c_str())))
    metadata->RemoveArray(into.c_str());
  if (auto* labels = vtkStringArray::SafeDownCast(metadata->GetAbstractArray(from.c_str())))
    labels->SetName(into.c_str());
  data->RemoveArray(target.c_str());
  data->GetArray(source.name.c_str())->SetName(target.c_str());
  data->SetActiveScalars(target.c_str());
}

std::vector<Label> storedLabels(vtkDataSet* mesh, const ScalarField& field) {
  std::vector<Label> labels;
  if (!mesh || !attributes(mesh, field.association)->HasArray(field.name.c_str())) {
    return labels;
  }
  auto* stored = vtkStringArray::SafeDownCast(
      mesh->GetFieldData()->GetAbstractArray(labelsArrayName(mesh, field).c_str()));
  std::set<double> seen;
  for (vtkIdType i = 0; stored && i < stored->GetNumberOfValues(); ++i) {
    if (auto entry = readLabel(stored->GetValue(i)); entry && seen.insert(entry->value).second)
      labels.push_back(std::move(*entry));
  }
  return labels;
}

void storeLabels(vtkDataSet* mesh, const ScalarField& field, const ScalarAnalysis& analysis) {
  if (!mesh) {
    return;
  }
  const std::vector<Label>& labels = analysis.labels;
  auto* array = arrayForAssociation(mesh, field.name, field.association);
  if (isTextField(array)) {
    auto* stored = writeLabels(mesh, field, labels);
    setFileDictionary(array, automaticTextLabels(analysis) ? nullptr : stored);
    return;
  }
  // Only the first part is exported. A value used solely elsewhere needs a label here.
  const bool plain = detectsCategories(analysis.usage.size(), analysis.missing.primary > 0) &&
                     std::is_sorted(labels.begin(), labels.end(), Label::byValue) &&
                     std::all_of(labels.begin(), labels.end(), [&analysis](const Label& label) {
                       return label.name.empty() && analysis.usageOf(label.value).primary > 0;
                     });
  if (plain || !analysis.categorical) {
    mesh->GetFieldData()->RemoveArray(labelsArrayName(mesh, field).c_str());
  } else {
    writeLabels(mesh, field, labels);
  }
}

bool isTextField(vtkDataArray* array) {
  return array && array->HasInformation() && array->GetInformation()->Has(codedTextKey());
}

namespace {

void restoreText(vtkDataSet* mesh,
                 vtkDataSet* output,
                 const ScalarField& field,
                 vtkDataArray* coded) {
  std::map<double, std::string> names;
  for (const auto& label : storedLabels(mesh, field))
    names.emplace(label.value, textValue(label));

  vtkNew<vtkStringArray> text;
  text->SetName(field.name.c_str());
  text->SetNumberOfValues(coded->GetNumberOfTuples());
  for (vtkIdType i = 0; i < coded->GetNumberOfTuples(); ++i) {
    const double value = coded->GetTuple1(i);
    if (!std::isnan(value)) {
      const auto found = names.find(value);
      text->SetValue(i, found == names.end() ? categoryText(value) : found->second);
    }
  }
  auto* original = vtkStringArray::SafeDownCast(coded->GetInformation()->Get(codedTextKey()));
  if (original && original->GetNumberOfValues())
    output->GetFieldData()->AddArray(original);
  else
    output->GetFieldData()->RemoveArray(labelsArrayName(mesh, field).c_str());
  attributes(output, field.association)->AddArray(text);
}

// Share one dictionary across files. An extension can introduce text alongside a
// field already coded in the view, whose values must keep their meanings.
void codeTextField(const ScalarField& field, const std::vector<vtkDataSet*>& meshes) {
  const auto strings = [&field](vtkDataSet* mesh) {
    return vtkStringArray::SafeDownCast(
        attributes(mesh, field.association)->GetAbstractArray(field.name.c_str()));
  };
  if (std::none_of(meshes.begin(), meshes.end(), strings)) {
    return;
  }
  std::vector<Label> labels;
  std::map<std::string, double> codes;
  std::set<double> used;
  constexpr double missing = std::numeric_limits<double>::quiet_NaN();
  // Existing view IDs take priority. Add each file's explicit labels, including unused
  // ones, assigning a fresh view ID if another text already claims the number.
  const auto addLabels = [&](vtkDataSet* mesh) {
    for (const auto& label : storedLabels(mesh, field)) {
      auto [at, added] = codes.try_emplace(textValue(label), missing);
      if (added && used.insert(label.value).second) {
        at->second = label.value;
        labels.push_back(label);
      }
    }
  };
  const auto existing = std::find_if_not(meshes.begin(), meshes.end(), strings);
  if (existing != meshes.end())
    addLabels(*existing);
  for (auto* mesh : meshes) {
    if (strings(mesh))
      addLabels(mesh);
  }
  const size_t limit = std::max(kMaxCategories, codes.size());
  for (vtkDataSet* mesh : meshes) {
    auto* text = strings(mesh);
    for (vtkIdType i = 0; text && i < text->GetNumberOfValues(); ++i) {
      const auto& value = text->GetValue(i);
      if (!value.empty()) {
        codes.try_emplace(value, missing);
        if (codes.size() > limit) {
          return; // identifiers or free text
        }
      }
    }
  }
  double next = 0.0;
  for (auto& [text, code] : codes) {
    if (std::isnan(code)) {
      while (used.count(next)) {
        ++next;
      }
      code = next++;
      labels.push_back({code, text});
    }
  }
  for (vtkDataSet* mesh : meshes) {
    if (auto* text = strings(mesh)) {
      vtkNew<vtkDoubleArray> coded;
      coded->SetName(field.name.c_str());
      setFileDictionary(coded,
                        vtkStringArray::SafeDownCast(mesh->GetFieldData()->GetAbstractArray(
                            labelsArrayName(mesh, field).c_str())));
      coded->SetNumberOfTuples(text->GetNumberOfValues());
      for (vtkIdType i = 0; i < text->GetNumberOfValues(); ++i) {
        const auto& value = text->GetValue(i);
        coded->SetValue(i, value.empty() ? missing : codes.at(value));
      }
      attributes(mesh, field.association)->AddArray(coded);
    }
    writeLabels(mesh, field, labels);
  }
}

} // namespace

void codeTextArrays(const std::vector<vtkDataSet*>& meshes) {
  for (const auto association : {FieldAssociation::Point, FieldAssociation::Cell}) {
    std::map<std::string, std::vector<vtkDataSet*>> fields;
    for (vtkDataSet* mesh : meshes) {
      if (!mesh) {
        continue;
      }
      auto* data = attributes(mesh, association);
      for (int i = 0; i < data->GetNumberOfArrays(); ++i) {
        auto* array = data->GetAbstractArray(i);
        if (array->GetName() && array->GetNumberOfComponents() == 1 &&
            (vtkStringArray::SafeDownCast(array) || isTextField(data->GetArray(i)))) {
          fields[array->GetName()].push_back(mesh);
        }
      }
    }
    for (const auto& [name, group] : fields) {
      // A numeric scalar in another file already owns the values in this legend.
      const ScalarField field{name, association};
      const auto numeric = [&field](vtkDataSet* mesh) {
        auto* array = arrayForAssociation(mesh, field.name, field.association);
        return array && array->GetNumberOfComponents() == 1 && !isTextField(array);
      };
      if (std::none_of(meshes.begin(), meshes.end(), numeric)) {
        codeTextField(field, group);
        continue;
      }
      // A transform can introduce the conflict after text was already coded.
      for (auto* mesh : group) {
        auto* coded = arrayForAssociation(mesh, name, association);
        if (isTextField(coded))
          restoreText(mesh, mesh, field, coded);
      }
    }
  }
}

vtkSmartPointer<vtkDataSet> withTextArrays(vtkDataSet* mesh) {
  if (!mesh) {
    return nullptr;
  }
  vtkSmartPointer<vtkDataSet> copy;
  for (const auto association : {FieldAssociation::Point, FieldAssociation::Cell}) {
    auto* data = attributes(mesh, association);
    for (int index = 0; index < data->GetNumberOfArrays(); ++index) {
      vtkDataArray* coded = data->GetArray(index);
      if (!isTextField(coded)) {
        continue;
      }
      if (!copy) {
        copy.TakeReference(mesh->NewInstance());
        copy->ShallowCopy(mesh);
      }
      restoreText(mesh, copy, {coded->GetName(), association}, coded);
    }
  }
  return copy ? copy.GetPointer() : mesh;
}

CategoryColors fileCategoryColors(vtkLookupTable* table, const std::set<double>& values) {
  if (!table) {
    return {};
  }
  const vtkIdType entries = table->GetNumberOfTableValues();
  const bool byValue = std::all_of(values.begin(), values.end(), [entries](double value) {
    return value >= 0.0 && value < static_cast<double>(entries) && value == std::floor(value);
  });
  if (!byValue && static_cast<vtkIdType>(values.size()) > entries) {
    return {};
  }
  CategoryColors colors;
  vtkIdType rank = 0;
  for (const double value : values) {
    double rgba[4];
    table->GetTableValue(byValue ? static_cast<vtkIdType>(value) : rank++, rgba);
    colors[value] = {rgba[0], rgba[1], rgba[2]};
  }
  return colors;
}

vtkLookupTable* fileLookupTable(vtkDataArray* array) {
  if (!array) {
    return nullptr;
  }
  if (vtkLookupTable* attached = array->GetLookupTable()) {
    return attached;
  }
  return array->HasInformation()
             ? vtkLookupTable::SafeDownCast(array->GetInformation()->Get(fileTableKey()))
             : nullptr;
}

vtkSmartPointer<vtkLookupTable> buildLookupTable(const std::string& scalarName,
                                                 const ScalarAnalysis& analysis,
                                                 const double range[2]) {
  if (!analysis.categorical)
    return createColormapLookupTable(analysis.colormap, range);

  // Palette ranks follow numeric order, independent of the legend's order.
  std::vector<const Label*> sorted;
  sorted.reserve(analysis.labels.size());
  for (const Label& label : analysis.labels)
    sorted.push_back(&label);
  std::sort(sorted.begin(), sorted.end(), [](const Label* a, const Label* b) {
    return Label::byValue(*a, *b);
  });

  auto lut = vtkSmartPointer<vtkLookupTable>::New();
  const auto count = static_cast<vtkIdType>(sorted.size());
  lut->SetNumberOfTableValues(count);
  lut->SetIndexedLookup(1);
  const auto& nan = analysis.coloring.nanColor;
  lut->SetNanColor(nan[0], nan[1], nan[2], 1.0);
  vtkNew<vtkDoubleArray> values;
  vtkNew<vtkStringArray> names;
  values->SetNumberOfValues(count);
  names->SetNumberOfValues(count);
  for (size_t rank = 0; rank < sorted.size(); ++rank) {
    const Label& label = *sorted[rank];
    const auto row = static_cast<vtkIdType>(rank);
    const auto rgb = categoryColor(analysis.coloring, analysis.fileColors, label.value, rank);
    lut->SetTableValue(row, rgb[0], rgb[1], rgb[2], 1.0);
    values->SetValue(row, label.value);
    std::string text = analysis.displayValue(label.value);
    if (!label.name.empty()) {
      text += " " + label.name;
    } else if (scalarName == kPaintedField) {
      if (const auto hex = paintedHex(label.value)) {
        char color[8];
        std::snprintf(color, sizeof(color), "#%06x", static_cast<unsigned>(*hex) & 0xFFFFFFU);
        text = color;
      }
    }
    names->SetValue(row, text);
  }
  // SetAnnotation rebuilds VTK's index on every call. Install the final arrays once.
  lut->SetAnnotations(values, names);
  lut->Build();
  return lut;
}

vtkSmartPointer<vtkLookupTable> createColormapLookupTable(const ColormapChoice& colormap,
                                                          const double range[2]) {
  constexpr int kEntries = 256;
  auto lut = vtkSmartPointer<vtkLookupTable>::New();
  lut->SetNumberOfTableValues(kEntries);
  for (int i = 0; i < kEntries; ++i) {
    const std::array<double, 3> rgb =
        sampleColormap(*colormap.map, i / (kEntries - 1.0), colormap.reversed);
    lut->SetTableValue(i, rgb[0], rgb[1], rgb[2], 1.0);
  }
  lut->SetRange(range);
  if (colormap.outside == OutOfRange::Gray) {
    const double gray[4] = {kOutOfRangeGray[0], kOutOfRangeGray[1], kOutOfRangeGray[2], 1.0};
    lut->SetBelowRangeColor(gray);
    lut->SetAboveRangeColor(gray);
    lut->UseBelowRangeColorOn();
    lut->UseAboveRangeColorOn();
  }

  double meshColor[3];
  vtkNew<vtkNamedColors> colors;
  colors->GetColorRGB("Grey", meshColor);
  const double nanColor[4] = {meshColor[0], meshColor[1], meshColor[2], 1.0};
  lut->SetNanColor(nanColor);
  // The NaN and gray colors came after the table values, which copied the old ones.
  lut->BuildSpecialColors();
  return lut;
}

bool mapScalar(vtkDataSet* mesh,
               vtkDataSetMapper* mapper,
               const ScalarField& field,
               bool categorical,
               vtkLookupTable* lut,
               const double range[2]) {
  vtkDataArray* arr = mapper ? arrayForAssociation(mesh, field.name, field.association) : nullptr;
  if (!arr || arr->GetNumberOfComponents() != 1) {
    if (mapper) {
      mapper->ScalarVisibilityOff();
    }
    return false;
  }
  if (vtkLookupTable* attached = arr->GetLookupTable()) {
    arr->GetInformation()->Set(fileTableKey(), attached);
    arr->SetLookupTable(nullptr);
  }

  // By name, not the mesh's active scalars: tiles draw different fields of one mesh.
  const bool cell = field.association == FieldAssociation::Cell;
  if (cell) {
    mapper->SetScalarModeToUseCellFieldData();
  } else {
    mapper->SetScalarModeToUsePointFieldData();
  }
  mapper->SelectColorArray(field.name.c_str());
  mapper->SetColorModeToMapScalars();
  mapper->ScalarVisibilityOn();
  // Interpolate the scalar across the triangle and map afterwards, so nodal
  // fields get a smooth colormap-correct gradient. Cell fields (and indexed
  // categorical LUTs) must stay flat per cell.
  mapper->SetInterpolateScalarsBeforeMapping((!cell && !categorical) ? 1 : 0);
  mapper->SetLookupTable(lut);
  mapper->SetScalarRange(range);
  return true;
}

std::vector<ScalarField> collectFields(const std::vector<vtkDataSet*>& meshes, int components) {
  std::set<std::string> pointNames;
  std::set<std::string> cellNames;
  const auto collect = [components](vtkDataSetAttributes* data, std::set<std::string>& names) {
    for (int i = 0; data && i < data->GetNumberOfArrays(); ++i) {
      vtkDataArray* array = data->GetArray(i);
      if (array && array->GetName() && array->GetNumberOfComponents() == components) {
        names.insert(array->GetName());
      }
    }
  };
  for (vtkDataSet* mesh : meshes) {
    if (mesh) {
      collect(mesh->GetPointData(), pointNames);
      collect(mesh->GetCellData(), cellNames);
    }
  }
  std::vector<ScalarField> fields;
  fields.reserve(pointNames.size() + cellNames.size());
  for (const std::string& name : pointNames) {
    fields.push_back({name, FieldAssociation::Point});
  }
  for (const std::string& name : cellNames) {
    fields.push_back({name, FieldAssociation::Cell});
  }
  return fields;
}
