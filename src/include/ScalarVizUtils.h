#pragma once

#include "Colormaps.h"
#include "ProbeTrace.h"
#include "ScalarField.h"

#include <array>
#include <chrono>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <vtkDataSet.h>
#include <vtkDataSetMapper.h>
#include <vtkLookupTable.h>
#include <vtkSmartPointer.h>

class TemporalSource;

// A category of a field: the value its array stores and the name shown for it, which may
// be empty.
struct Label {
  double value = 0.0;
  std::string name;

  bool operator==(const Label& other) const {
    return value == other.value && name == other.name;
  }
  static bool byValue(const Label& a, const Label& b) {
    return a.value < b.value;
  }
};

// How a category's value reads: "2", or "0.25" for one that is not whole.
std::string categoryText(double value);

/// The tuples of a one-component array that a write changed, each with the value it had.
using TupleChanges = std::vector<std::pair<vtkIdType, double>>;

/// Gives each changed tuple the value it had.
void restoreTuples(vtkDataArray* array, const TupleChanges& changes);

// Result of scalar field analysis — computed once, passed around.
struct ScalarAnalysis {
  bool categorical = false;
  // Only the first part is editable. Other parts can keep a value in use after a recode.
  struct Usage {
    vtkIdType primary = 0;
    bool elsewhere = false;
  };
  std::map<double, Usage> usage;
  Usage missing;
  bool hasNaN() const {
    return missing.primary || missing.elsewhere;
  }
  bool floatValues = false;
  Usage usageOf(double value) const;
  // A custom order stays as supplied. Otherwise keep added or changed IDs sorted.
  void keepOrder(std::vector<Label>& updated) const;
  std::set<double> uniqueValues() const;
  std::string displayValue(double value) const;
  // True when this value first appears or disappears in the editable part.
  bool adjust(double value, vtkIdType delta);
  void readColors(const std::vector<vtkDataSet*>& meshes, const ScalarField& field);
  // A categorical field's categories in the legend's order. Every value on the mesh has
  // one; one may also wait for a value the mesh lacks yet.
  std::vector<Label> labels;
  CategoryColoring coloring; // categorical fields
  // The colors the file gives every category, which the Default palette draws; empty
  // when it gives none or misses one.
  CategoryColors fileColors;
  // Continuous fields only. A cyclic domain (e.g. a phase field wrapping at the
  // cycle length) starts on a cyclic map, whose two ends share a color, so the
  // wrap shows no false seam.
  ColormapChoice colormap;
};

std::vector<vtkDataSet*> rawMeshPointers(const std::vector<vtkSmartPointer<vtkDataSet>>& meshes);

// Fetch a named array from the point- or cell-data container of a dataset.
// Returns nullptr if the mesh is null or the array is absent.
vtkDataArray*
arrayForAssociation(vtkDataSet* mesh, const std::string& name, FieldAssociation association);

// Inspect scalar field across all meshes: 2 to 20 distinct finite values, or one plus NaN,
// are categorical. NaNs are tracked separately from the finite values. A
// categorical field takes fileColors from the first array that carries a table (see
// fileCategoryColors), or for vv_scalar from the colors its values encode. labels are the
// categories the field already has. They raise the detection limit to at least their
// count. Values on the mesh that lack labels get them, in ascending order if sorted.
ScalarAnalysis analyzeScalar(const std::vector<vtkDataSet*>& meshes,
                             const std::string& scalarName,
                             FieldAssociation association,
                             std::vector<Label> labels = {});

// Replace an existing scalar with a transform result and its label dictionary.
void replaceScalar(vtkDataSet* mesh, const ScalarField& source, const std::string& target);

// The labels a file keeps for field: the entries of its field data's text array
// "<field>.labels", each "2=LAA" or "2" for a label without a name, in the list's order.
// When point and cell fields share a name, use ".point.labels" and ".cell.labels".
// If another field or unrelated metadata occupies that key, append ".1", ".2", etc.
// Entries with an invalid or repeated value are skipped.
std::vector<Label> storedLabels(vtkDataSet* mesh, const ScalarField& field);

// Stores labels only when the field's values alone cannot reproduce them on reload.
void storeLabels(vtkDataSet* mesh, const ScalarField& field, const ScalarAnalysis& analysis);

// Maps text to numeric codes shared across meshes for each point or cell field.
// Detects up to 20 distinct nonempty strings, or more with explicit labels. Empty strings are NaN.
// A numeric field with the same name and association takes precedence across files.
void codeTextArrays(const std::vector<vtkDataSet*>& meshes);

// True when saving this array writes its label names as text.
bool isTextField(vtkDataArray* array);

// mesh as a file should hold it: the arrays codeTextArrays turned are text again, each
// number as its label's name, or as itself without one. Restores the file's own dictionary
// unless edited. Shares every other array. Returns mesh if no array was coded.
vtkSmartPointer<vtkDataSet> withTextArrays(vtkDataSet* mesh);

// A point inside a mesh cell as the weights of the cell's points there: where a probe
// reads a field, in any frame of a time series whose topology stays the same.
struct CellPoint {
  vtkIdType cell = -1;
  std::vector<vtkIdType> points;
  std::vector<double> weights; // parallel to points
};

// Where vtkCellPicker reports a hit: parametric coordinates pcoords in sub-cell subId of
// cell cellId. std::nullopt when the mesh lacks the cell.
std::optional<CellPoint>
cellPointAtPick(vtkDataSet* mesh, vtkIdType cellId, int subId, const double pcoords[3]);

// The value of a one-component field of mesh at a point inside a cell. A point field is
// interpolated with the point's weights, except a categorical one, which takes the value
// of the vertex that weighs most because categories do not blend; a cell field gives the
// cell's value. Only the field's array is read, so mesh may be a frame without geometry.
// std::nullopt when the mesh lacks the field or its values there.
std::optional<double> fieldValueAt(vtkDataSet* mesh,
                                   const ScalarField& field,
                                   const ScalarAnalysis& analysis,
                                   const CellPoint& at);

// fieldValueAt where vtkCellPicker reports a hit (see cellPointAtPick).
std::optional<double> fieldValueAtPick(vtkDataSet* mesh,
                                       const std::string& name,
                                       FieldAssociation association,
                                       const ScalarAnalysis& analysis,
                                       vtkIdType cellId,
                                       int subId,
                                       const double pcoords[3]);

// Reads frames of source that trace still lacks, in its order, until budget has passed
// (at least one): each into frame, a dataset of the series' type apart from the one on
// screen, then the field's value at `at` there, NaN where the frame has none. The field
// must be among those source streams (TemporalSource::setActiveArrays). Returns the frames read.
int readTraceFrames(TemporalSource& source,
                    vtkDataSet* frame,
                    const CellPoint& at,
                    const ScalarField& field,
                    const ScalarAnalysis& analysis,
                    ProbeTrace& trace,
                    std::chrono::steady_clock::duration budget);

// The smallest and largest finite values of the field across every mesh; infinities
// and NaN are left out. false when there are no finite values.
bool computeScalarGlobalRange(const std::vector<vtkDataSet*>& meshes,
                              const std::string& scalarName,
                              FieldAssociation association,
                              double outRange[2]);

// Counts of the scalar's values across every mesh in bins equal-width bins over
// range; the last bin includes range[1], and values outside range and NaN are left
// out. A range that is not finite gives no counts.
std::vector<size_t> computeScalarHistogram(const std::vector<vtkDataSet*>& meshes,
                                           const std::string& scalarName,
                                           FieldAssociation association,
                                           const double range[2],
                                           size_t bins);

// Continuous LUT sampled from a colormap; values outside range take its end colors,
// or gray when colormap.outside asks for it.
vtkSmartPointer<vtkLookupTable> createColormapLookupTable(const ColormapChoice& colormap,
                                                          const double range[2]);

// The colors table gives categories with these values: the entry each value indexes when
// every value is a whole number inside the table, else the entries in order; none when the
// table has fewer entries than there are values. Alpha is left out.
CategoryColors fileCategoryColors(vtkLookupTable* table, const std::set<double>& values);

// The table a file attached to array, as VTK's legacy reader does with a LOOKUP_TABLE
// section; nullptr without one. Still found after mapScalar takes it off the array.
vtkLookupTable* fileLookupTable(vtkDataArray* array);

// Build LUT from a pre-computed ScalarAnalysis: a categorical one in analysis.coloring with
// a row per label, annotated with its value and name ("2 LAA"), a continuous one in
// analysis.colormap.
vtkSmartPointer<vtkLookupTable> buildLookupTable(const std::string& scalarName,
                                                 const ScalarAnalysis& analysis,
                                                 const double range[2]);

// Draws mesh's field through lut over range; false, and plain geometry, when the mesh lacks
// it. A table the file attached to the array moves off it (see fileLookupTable), since
// vtkMapper would draw with that one.
bool mapScalar(vtkDataSet* mesh,
               vtkDataSetMapper* mapper,
               const ScalarField& field,
               bool categorical,
               vtkLookupTable* lut,
               const double range[2]);

// The arrays of this many components across every mesh, without repeats: point arrays
// sorted by name, then cell arrays. 1 gives the colorable scalars, 3 the vectors.
std::vector<ScalarField> collectFields(const std::vector<vtkDataSet*>& meshes, int components);
