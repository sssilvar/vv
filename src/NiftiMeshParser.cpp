#include "MeshParser.h"
#include "SegmentationFiles.h"

#include <array>
#include <cmath>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include <vtkDataArray.h>
#include <vtkDiscreteFlyingEdges3D.h>
#include <vtkErrorCode.h>
#include <vtkImageConstantPad.h>
#include <vtkImageData.h>
#include <vtkMatrix4x4.h>
#include <vtkNIFTIImageReader.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPolyData.h>
#include <vtkTransform.h>
#include <vtkTransformFilter.h>

namespace {

// More distinct values than this means an intensity image (such as CT), not a label map.
constexpr std::size_t kMaxLabels = 256;

bool isIntegerType(int type) {
  switch (type) {
  case VTK_CHAR:
  case VTK_SIGNED_CHAR:
  case VTK_UNSIGNED_CHAR:
  case VTK_SHORT:
  case VTK_UNSIGNED_SHORT:
  case VTK_INT:
  case VTK_UNSIGNED_INT:
  case VTK_LONG:
  case VTK_UNSIGNED_LONG:
  case VTK_LONG_LONG:
  case VTK_UNSIGNED_LONG_LONG:
    return true;
  default:
    return false;
  }
}

// Nonzero labels in ascending order; false when there are more than kMaxLabels.
// Labels occupy long runs, so skipping repeats avoids most set lookups.
bool collectLabels(vtkDataArray* scalars, std::set<double>& labels) {
  const vtkIdType count = scalars->GetNumberOfTuples();
  double previous = 0.0;
  for (vtkIdType i = 0; i < count; ++i) {
    const double value = scalars->GetComponent(i, 0);
    if (value == previous || value == 0.0)
      continue;
    previous = value;
    if (labels.insert(value).second && labels.size() > kMaxLabels)
      return false;
  }
  return true;
}

// The voxel-to-world mapping, preferring sform over qform as NIfTI readers conventionally
// do; null without a usable one. A degenerate matrix would collapse the volume.
vtkMatrix4x4* worldMatrix(vtkNIFTIImageReader* reader) {
  for (vtkMatrix4x4* matrix : {reader->GetSFormMatrix(), reader->GetQFormMatrix()}) {
    if (matrix && std::abs(matrix->Determinant()) > 0.0)
      return matrix;
  }
  return nullptr;
}

std::vector<vtkSmartPointer<vtkDataSet>>
labelSurfaces(vtkImageData* image,
              const std::set<double>& labels,
              const std::map<long long, LabelStyle>& styles,
              vtkTransform* toWorld,
              std::vector<double>& partLabels) {
  std::vector<vtkSmartPointer<vtkDataSet>> parts;
  vtkNew<vtkDiscreteFlyingEdges3D> surfaces;
  surfaces->SetInputData(image);
  surfaces->ComputeNormalsOff();
  surfaces->ComputeGradientsOff();
  surfaces->ComputeScalarsOff();
  vtkNew<vtkTransformFilter> transform;
  transform->SetInputConnection(surfaces->GetOutputPort());
  transform->SetTransform(toWorld);

  for (const double label : labels) {
    surfaces->SetValue(0, label);
    transform->Update();
    if (transform->GetPolyDataOutput()->GetNumberOfCells() == 0)
      continue;
    auto part = vtkSmartPointer<vtkPolyData>::New();
    part->ShallowCopy(transform->GetPolyDataOutput());
    const auto value = static_cast<long long>(label);
    const auto style = styles.find(value);
    const bool named = style != styles.end() && !style->second.name.empty();
    parser::setPartName(part, named ? style->second.name : "Label " + std::to_string(value));
    if (style != styles.end() && style->second.color) {
      const auto& [red, green, blue] = *style->second.color;
      parser::setPartColor(part, red, green, blue);
    }
    parts.emplace_back(part);
    partLabels.push_back(label);
  }
  return parts;
}

// The file's grid without surfaces. A label map also gets its nonzero labels; empty when the
// file failed to load.
std::optional<Volume> readVolume(const std::string& filename, std::set<double>& labels) {
  vtkNew<vtkNIFTIImageReader> reader;
  if (!reader->CanReadFile(filename.c_str())) {
    std::cerr << "Not a NIfTI file: " << filename << '\n';
    return {};
  }
  reader->SetFileName(filename.c_str());
  reader->Update();
  vtkImageData* image = reader->GetOutput();
  vtkDataArray* scalars = image ? image->GetPointData()->GetScalars() : nullptr;
  // A file that ends early leaves the scalars allocated.
  if (reader->GetErrorCode() != vtkErrorCode::NoError || !scalars ||
      scalars->GetNumberOfTuples() == 0) {
    std::cerr << "Failed to read NIfTI file: " << filename << '\n';
    return {};
  }
  if (scalars->GetNumberOfComponents() != 1) {
    std::cerr << "Only single-component 3D NIfTI volumes are supported: " << filename << '\n';
    return {};
  }

  Volume grid;
  // Detached from the reader, which goes away with this call.
  grid.image = vtkSmartPointer<vtkImageData>::New();
  grid.image->ShallowCopy(image);
  grid.toWorld = vtkSmartPointer<vtkMatrix4x4>::New();
  if (vtkMatrix4x4* matrix = worldMatrix(reader))
    grid.toWorld->DeepCopy(matrix);

  const double slope = reader->GetRescaleSlope();
  if (isIntegerType(scalars->GetDataType()) && (slope == 0.0 || slope == 1.0) &&
      reader->GetRescaleIntercept() == 0.0 && collectLabels(scalars, labels)) {
    grid.kind = VolumeKind::Labels;
  }
  return grid;
}

} // namespace

parser::Result parser::nifti(const std::string& filename) {
  std::set<double> labels;
  auto grid = readVolume(filename, labels);
  std::vector<vtkSmartPointer<vtkDataSet>> parts;
  if (grid && grid->kind == VolumeKind::Labels) {
    if (labels.empty()) {
      std::cerr << "NIfTI label map has no labeled voxels: " << filename << '\n';
      return {};
    }
    const auto styles = labelsBeside(filename);
    vtkNew<vtkTransform> toWorld;
    toWorld->SetMatrix(grid->toWorld);
    // Flying edges needs at least two samples on every axis.
    if (grid->image->GetDataDimension() == 3)
      parts = labelSurfaces(grid->image, labels, styles, toWorld, grid->labels);
    if (parts.empty()) {
      // One label fills the grid, or the grid is one voxel thick. Adding a background border
      // gives the labels a surface.
      std::array<int, 6> extent{};
      grid->image->GetExtent(extent.data());
      for (size_t axis = 0; axis < 3; ++axis) {
        --extent[2 * axis];
        ++extent[2 * axis + 1];
      }
      vtkNew<vtkImageConstantPad> pad;
      pad->SetInputData(grid->image);
      pad->SetOutputWholeExtent(extent.data());
      pad->Update();
      parts = labelSurfaces(pad->GetOutput(), labels, styles, toWorld, grid->labels);
    }
  }
  return {std::move(parts), nullptr, std::move(grid)};
}

std::optional<Volume> parser::niftiIntensity(const std::string& filename) {
  std::set<double> labels;
  auto grid = readVolume(filename, labels);
  return grid && grid->kind == VolumeKind::Intensity ? std::move(grid) : std::nullopt;
}
