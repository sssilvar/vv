#include "VolumeScene.h"

#include <algorithm>
#include <cmath>
#include <vtkDataArray.h>
#include <vtkImageSliceMapper.h>
#include <vtkPointData.h>

namespace {

// Translucent enough to read the image through a filled mask.
constexpr double kFillOpacity = 0.45;

const Volume& referenceVolume(const std::vector<LoadedVolume>& volumes) {
  const auto intensity = std::find_if(volumes.begin(), volumes.end(), [](const LoadedVolume& v) {
    return v.volume.kind == VolumeKind::Intensity;
  });
  return (intensity != volumes.end() ? *intensity : volumes.front()).volume;
}

// The permutation of voxel axes that best follows the world axes, so an oblique
// grid still gets one view per voxel axis.
std::array<int, 3> matchVoxelAxes(vtkMatrix4x4* toWorld) {
  std::array<int, 3> axes{0, 1, 2};
  std::array<int, 3> best = axes;
  double bestScore = -1.0;
  do {
    double score = 0.0;
    for (int world = 0; world < 3; ++world) {
      const int voxel = axes[static_cast<size_t>(world)];
      double norm = 0.0;
      for (int row = 0; row < 3; ++row) {
        norm += toWorld->GetElement(row, voxel) * toWorld->GetElement(row, voxel);
      }
      score += std::abs(toWorld->GetElement(world, voxel)) / std::max(std::sqrt(norm), 1e-12);
    }
    if (score > bestScore) {
      bestScore = score;
      best = axes;
    }
  } while (std::next_permutation(axes.begin(), axes.end()));
  return best;
}

// The 1st and 99th percentiles, from at most about a million voxels.
std::array<double, 2> robustRange(vtkDataArray* scalars) {
  const vtkIdType count = scalars->GetNumberOfTuples();
  const vtkIdType stride = std::max<vtkIdType>(1, count / 1'000'000);
  std::vector<double> samples;
  samples.reserve(static_cast<size_t>(count / stride + 1));
  for (vtkIdType i = 0; i < count; i += stride) {
    const double value = scalars->GetComponent(i, 0);
    if (std::isfinite(value)) {
      samples.push_back(value);
    }
  }
  if (samples.empty()) {
    return {0.0, 1.0};
  }
  const auto at = [&samples](double fraction) {
    const auto nth = samples.begin() + static_cast<std::ptrdiff_t>(
                                           fraction * static_cast<double>(samples.size() - 1));
    std::nth_element(samples.begin(), nth, samples.end());
    return *nth;
  };
  const double low = at(0.01);
  const double high = at(0.99);
  return {low, high > low ? high : low + 1.0};
}

bool sameGrid(const Volume& a, const Volume& b) {
  const auto close = [](double x, double y) { return std::abs(x - y) <= 1e-6; };
  const int* dims = a.image->GetDimensions();
  const double* spacing = a.image->GetSpacing();
  const double* toWorld = a.toWorld->GetData();
  return std::equal(dims, dims + 3, b.image->GetDimensions()) &&
         std::equal(spacing, spacing + 3, b.image->GetSpacing(), close) &&
         std::equal(toWorld, toWorld + 16, b.toWorld->GetData(), close);
}

// Gives the slice's empty pixels the visible parts of one label map, whose values step by
// across and down.
template <typename T>
void fillParts(const T* values,
               vtkIdType across,
               vtkIdType down,
               size_t width,
               const std::map<double, std::uint16_t>& ids,
               const std::vector<bool>& visible,
               std::vector<std::uint16_t>& parts) {
  // Labels occupy long runs, so skipping repeats avoids most lookups.
  T previous{};
  std::uint16_t id = 0;
  for (size_t at = 0; at < parts.size(); ++at) {
    const T value = values[static_cast<vtkIdType>(at % width) * across +
                           static_cast<vtkIdType>(at / width) * down];
    if (value != previous) {
      previous = value;
      const auto found = ids.find(static_cast<double>(value));
      id = found != ids.end() && visible[found->second - size_t{1}] ? found->second : 0;
    }
    if (parts[at] == 0) {
      parts[at] = id;
    }
  }
}

} // namespace

VolumeScene::VolumeScene(const std::vector<LoadedVolume>& volumes,
                         const std::vector<std::array<double, 3>>& partColors) {
  const Volume& reference = referenceVolume(volumes);
  toWorld_->DeepCopy(reference.toWorld);
  vtkMatrix4x4::Invert(toWorld_, fromWorld_);
  reference.image->GetDimensions(dims_.data());
  reference.image->GetSpacing(spacing_.data());
  voxelAxis_ = matchVoxelAxes(toWorld_);
  for (size_t axis = 0; axis < 3; ++axis) {
    cursor_[axis] = dims_[axis] / 2;
  }

  if (reference.kind == VolumeKind::Intensity) {
    intensity_ = reference.image;
    const auto range = robustRange(intensity_->GetPointData()->GetScalars());
    initialWindow_ = range[1] - range[0];
    grayProperty_->SetColorWindow(initialWindow_);
    grayProperty_->SetColorLevel(0.5 * (range[0] + range[1]));
    grayProperty_->SetInterpolationTypeToLinear();
    for (size_t view = 0; view < 3; ++view) {
      vtkNew<vtkImageSliceMapper> mapper;
      mapper->SetInputData(intensity_);
      mapper->SetOrientation(voxelAxis_[view]);
      mapper->SetSliceNumber(cursor_[static_cast<size_t>(voxelAxis_[view])]);
      auto plane = vtkSmartPointer<vtkImageSlice>::New();
      plane->SetMapper(mapper);
      plane->SetProperty(grayProperty_);
      plane->SetUserMatrix(toWorld_);
      planes_.push_back(plane);
    }
  }

  setLabels(volumes, partColors);
}

void VolumeScene::setLabels(const std::vector<LoadedVolume>& volumes,
                            const std::vector<std::array<double, 3>>& partColors) {
  partColors_ = partColors;
  partVisible_.assign(partColors.size(), true);
  buildLabelMaps(volumes, referenceVolume(volumes));
  labelTable_->SetNumberOfTableValues(static_cast<vtkIdType>(partColors_.size() + 1));
  labelTable_->SetTableRange(0.0, static_cast<double>(partColors_.size()));
  updateLabelTable();
}

void VolumeScene::buildLabelMaps(const std::vector<LoadedVolume>& volumes,
                                 const Volume& reference) {
  labelMaps_.clear();
  for (const LoadedVolume& loaded : volumes) {
    const Volume& volume = loaded.volume;
    if (volume.kind != VolumeKind::Labels || volume.labels.empty() ||
        loaded.firstPart + volume.labels.size() >= 0xFFFF) {
      continue;
    }
    LabelMap map;
    map.image = volume.image;
    for (size_t i = 0; i < volume.labels.size(); ++i) {
      map.ids[volume.labels[i]] = static_cast<std::uint16_t>(loaded.firstPart + i + 1);
    }

    // Label maps on another grid are sampled at the reference voxels' world positions.
    if (!sameGrid(volume, reference)) {
      vtkNew<vtkMatrix4x4> fromLabelWorld;
      vtkMatrix4x4::Invert(volume.toWorld, fromLabelWorld);
      vtkNew<vtkMatrix4x4> toLabel;
      vtkMatrix4x4::Multiply4x4(fromLabelWorld, toWorld_, toLabel);
      map.reslice = vtkSmartPointer<vtkImageReslice>::New();
      map.reslice->SetInputData(volume.image);
      map.reslice->SetResliceAxes(toLabel);
      map.reslice->SetInterpolationModeToNearestNeighbor();
      map.reslice->SetOutputSpacing(spacing_.data());
      map.reslice->SetOutputOrigin(0.0, 0.0, 0.0);
    }
    labelMaps_.push_back(std::move(map));
  }
}

void VolumeScene::updateLabelTable() {
  labelTable_->SetTableValue(0, 0.0, 0.0, 0.0, 0.0);
  const double alpha = outline_ ? 1.0 : kFillOpacity;
  for (size_t part = 0; part < partColors_.size(); ++part) {
    const auto& rgb = partColors_[part];
    labelTable_->SetTableValue(
        static_cast<vtkIdType>(part + 1), rgb[0], rgb[1], rgb[2], partVisible_[part] ? alpha : 0.0);
  }
  labelTable_->Modified();
}

bool VolumeScene::setCursor(const std::array<int, 3>& voxel) {
  std::array<int, 3> clamped{};
  for (size_t axis = 0; axis < 3; ++axis) {
    clamped[axis] = std::clamp(voxel[axis], 0, dims_[axis] - 1);
  }
  if (clamped == cursor_) {
    return false;
  }
  cursor_ = clamped;
  for (size_t view = 0; view < planes_.size(); ++view) {
    auto* mapper = static_cast<vtkImageSliceMapper*>(planes_[view]->GetMapper());
    mapper->SetSliceNumber(cursor_[static_cast<size_t>(voxelAxis_[view])]);
  }
  return true;
}

std::array<double, 3> VolumeScene::voxelToWorld(const std::array<double, 3>& voxel) const {
  std::array<double, 4> point{
      voxel[0] * spacing_[0], voxel[1] * spacing_[1], voxel[2] * spacing_[2], 1.0};
  toWorld_->MultiplyPoint(point.data(), point.data());
  return {point[0], point[1], point[2]};
}

std::array<int, 3> VolumeScene::worldToVoxel(const std::array<double, 3>& world) const {
  std::array<double, 4> point{world[0], world[1], world[2], 1.0};
  fromWorld_->MultiplyPoint(point.data(), point.data());
  std::array<int, 3> voxel{};
  for (size_t axis = 0; axis < 3; ++axis) {
    voxel[axis] =
        std::clamp(static_cast<int>(std::lround(point[axis] / spacing_[axis])), 0, dims_[axis] - 1);
  }
  return voxel;
}

std::array<double, 6> VolumeScene::worldBounds() const {
  std::array<double, 6> bounds{1e300, -1e300, 1e300, -1e300, 1e300, -1e300};
  for (int corner = 0; corner < 8; ++corner) {
    const auto world = voxelToWorld({(corner & 1) ? dims_[0] - 1.0 : 0.0,
                                     (corner & 2) ? dims_[1] - 1.0 : 0.0,
                                     (corner & 4) ? dims_[2] - 1.0 : 0.0});
    for (size_t axis = 0; axis < 3; ++axis) {
      bounds[2 * axis] = std::min(bounds[2 * axis], world[axis]);
      bounds[2 * axis + 1] = std::max(bounds[2 * axis + 1], world[axis]);
    }
  }
  return bounds;
}

void VolumeScene::adjustWindowLevel(double windowDelta, double levelDelta) {
  const double window = grayProperty_->GetColorWindow() + windowDelta * initialWindow_;
  grayProperty_->SetColorWindow(std::max(window, 1e-3 * initialWindow_));
  grayProperty_->SetColorLevel(grayProperty_->GetColorLevel() + levelDelta * initialWindow_);
}

void VolumeScene::labelSlice(int axis, int index, vtkImageData* out) const {
  std::array<int, 6> extent{0, dims_[0] - 1, 0, dims_[1] - 1, 0, dims_[2] - 1};
  extent[static_cast<size_t>(2 * axis)] = index;
  extent[static_cast<size_t>(2 * axis + 1)] = index;
  const auto u = static_cast<size_t>(axis == 0 ? 1 : 0);
  const auto v = static_cast<size_t>(axis == 2 ? 1 : 2);
  const auto width = static_cast<size_t>(dims_[u]);
  const auto height = static_cast<size_t>(dims_[v]);

  // The last map is on top; the ones below fill what its visible parts leave empty.
  std::vector<std::uint16_t> parts(width * height);
  for (auto map = labelMaps_.rbegin(); map != labelMaps_.rend(); ++map) {
    vtkImageData* image = map->image;
    if (map->reslice) {
      map->reslice->SetOutputExtent(extent.data());
      map->reslice->UpdateWholeExtent();
      image = map->reslice->GetOutput();
    }
    const vtkIdType* steps = image->GetIncrements();
    const void* first = image->GetScalarPointer(extent[0], extent[2], extent[4]);
    switch (image->GetScalarType()) {
      vtkTemplateMacro(fillParts(static_cast<const VTK_TT*>(first),
                                 steps[u],
                                 steps[v],
                                 width,
                                 map->ids,
                                 partVisible_,
                                 parts));
    }
  }

  out->SetExtent(extent.data());
  out->SetSpacing(spacing_.data());
  out->AllocateScalars(VTK_UNSIGNED_SHORT, 1);
  auto* pixel = static_cast<std::uint16_t*>(out->GetScalarPointer());
  for (size_t row = 0; row < height; ++row) {
    for (size_t column = 0; column < width; ++column) {
      const size_t at = row * width + column;
      // Outlines keep the voxels where a part ends; the grid's border ends every part.
      const bool inside = outline_ && column > 0 && column + 1 < width && row > 0 &&
                          row + 1 < height && parts[at - 1] == parts[at] &&
                          parts[at + 1] == parts[at] && parts[at - width] == parts[at] &&
                          parts[at + width] == parts[at];
      *pixel++ = inside ? 0 : parts[at];
    }
  }
  out->Modified();
}

void VolumeScene::setOutline(bool enabled) {
  outline_ = enabled;
  updateLabelTable();
}

void VolumeScene::setPartVisible(size_t part, bool visible) {
  if (part < partVisible_.size()) {
    partVisible_[part] = visible;
    updateLabelTable();
  }
}
