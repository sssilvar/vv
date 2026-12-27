#pragma once
#include "MeshParser.h"

#include <array>
#include <memory>
#include <string>
#include <vector>
#include <vtkDataSet.h>
#include <vtkSmartPointer.h>

class TemporalSource;

struct MeshGroup {
  std::string name;
  std::vector<size_t> partIndices;
};

struct LoadedMeshes {
  std::vector<vtkSmartPointer<vtkDataSet>> meshes;
  std::vector<std::string> names;
  std::vector<std::string> partNames;
  std::vector<std::array<double, 3>> partColors;
  std::vector<bool> partHasColors;
  std::vector<MeshGroup> groups;
};

// A file's voxel grid, shown in the slice views.
struct LoadedVolume {
  Volume volume;
  std::string path;
  size_t firstPart = 0; // Labels: the mesh index of volume.labels' first part
};

struct MeshLoadResult {
  bool ok = false;
  int exitCode = 0;
  std::string error;
  LoadedMeshes meshes;
  // Non-null and playable when a temporal file was loaded; meshes[temporalMesh] is
  // the rendered object playback streams successive frames into. Only the first
  // temporal file plays.
  std::shared_ptr<TemporalSource> temporal;
  std::vector<LoadedVolume> volumes;
  size_t temporalMesh = 0;
  bool usedReader = false; // The imported file may have a writable suffix but a private format.
};

// Only called for named inputs that no built-in parser recognizes.
using MeshReader = std::optional<parser::Result>(const std::string&, std::string& error);
MeshLoadResult loadMeshes(const std::vector<std::string>& meshfiles,
                          MeshReader* fallback = nullptr);

// Adds what a parser read from the file, which must hold parts or a volume.
void appendFile(MeshLoadResult& result, const std::string& filename, parser::Result parsed);

// Without an intensity volume, adds the one found beside the first segmentation that has one.
void addCompanionVolume(MeshLoadResult& result);

// Merges every file into one group so they share a view. Parts of a multipart file, and
// parts named the same in several files, get their file name as a prefix, including
// folders when needed. Files appended to a merged result join its group in another call.
void overlayGroups(LoadedMeshes& meshes);
