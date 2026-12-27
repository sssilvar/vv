#include "MeshLoading.h"

#include "SegmentationFiles.h"
#include "TemporalSource.h"
#include "mesh_utils.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <map>
#include <set>
#include <system_error>
#include <vtkDataArray.h>
#include <vtkFieldData.h>
#include <vtkStringArray.h>

namespace {

std::string basenameOf(const std::string& path) {
  const size_t slash = path.find_last_of("/\\");
  if (slash == std::string::npos) {
    return path;
  }
  return path.substr(slash + 1);
}

// Keep the differing folders when several paths end in the same file name.
size_t sharedDirectoryLength(const std::set<std::string>& paths) {
  const auto& first = *paths.begin();
  const auto& last = *paths.rbegin();
  size_t length = 0;
  for (size_t i = 0; i < std::min(first.size(), last.size()) && first[i] == last[i]; ++i) {
    if (first[i] == '/' || first[i] == '\\')
      length = i + 1;
  }
  return length;
}

std::string partNameFromMesh(vtkDataSet* mesh) {
  if (!mesh || !mesh->GetFieldData()) {
    return "";
  }
  auto* nameArray =
      vtkStringArray::SafeDownCast(mesh->GetFieldData()->GetAbstractArray("vv_part_name"));
  if (!nameArray || nameArray->GetNumberOfValues() == 0) {
    return "";
  }
  return nameArray->GetValue(0);
}

bool partColorFromMesh(vtkDataSet* mesh, std::array<double, 3>& color) {
  if (!mesh || !mesh->GetFieldData()) {
    return false;
  }
  auto* colorArray = vtkDataArray::SafeDownCast(mesh->GetFieldData()->GetArray("vv_part_color"));
  if (!colorArray || colorArray->GetNumberOfTuples() == 0 ||
      colorArray->GetNumberOfComponents() != 3) {
    return false;
  }
  colorArray->GetTuple(0, color.data());
  return true;
}

class TempFileCleanup {
public:
  // std::filesystem::remove(path, error_code) is noexcept, so this never throws;
  // clang-tidy can't model that, hence the suppression.
  ~TempFileCleanup() { // NOLINT(bugprone-exception-escape)
    for (const std::string& tmpFile : tmpFiles_) {
      std::error_code ec;
      std::filesystem::remove(tmpFile, ec);
    }
  }

  void add(const std::string& tmpFile) {
    tmpFiles_.push_back(tmpFile);
  }

private:
  std::vector<std::string> tmpFiles_;
};

} // namespace

MeshLoadResult loadMeshes(const std::vector<std::string>& meshfiles, MeshReader* fallback) {
  MeshLoadResult result;
  TempFileCleanup tmpCleanup;

  for (const std::string& filename : meshfiles) {
    std::string realFilename = filename;

    if (filename == "-") {
      std::string tmpFile = stdinToTempFile();
      if (tmpFile.empty()) {
        result.exitCode = 5;
        result.error = "Failed to read stdin into a temporary file";
        return result;
      }
      realFilename = tmpFile;
      tmpCleanup.add(tmpFile);
    } else {
      std::error_code ec;
      if (!std::filesystem::exists(filename, ec)) {
        result.exitCode = 1;
        result.error = "Error: File does not exist: " + filename;
        return result;
      }
    }

    auto parsed = parser::parseFile(realFilename);
    if (!parsed && fallback && filename != "-") {
      parsed = fallback(realFilename, result.error);
      result.usedReader = parsed.has_value();
    }
    if (!parsed) {
      result.exitCode = 2;
      result.error = "No suitable parser found for file: " + filename;
      return result;
    }
    if (parsed->parts.empty() && !parsed->volume) {
      result.exitCode = 3;
      if (result.error.empty())
        result.error = "Failed to parse mesh: " + filename;
      return result;
    }
    appendFile(result, filename, std::move(*parsed));
  }

  result.ok = true;
  return result;
}

void appendFile(MeshLoadResult& result, const std::string& filename, parser::Result parsed) {
  const size_t firstPart = result.meshes.meshes.size();
  MeshGroup group;
  group.name = basenameOf(filename);
  if (parsed.volume) {
    result.volumes.push_back({std::move(*parsed.volume), filename, firstPart});
  }
  if (parsed.parts.empty()) {
    return; // a volume without surfaces shows only in the slice views
  }
  if (!result.temporal && parsed.temporal && parsed.temporal->playable()) {
    result.temporal = std::move(parsed.temporal);
    result.temporalMesh = firstPart;
  }

  for (size_t partIndex = 0; partIndex < parsed.parts.size(); ++partIndex) {
    const auto& mesh = parsed.parts[partIndex];
    result.meshes.meshes.push_back(mesh);
    result.meshes.names.push_back(filename);
    const std::string parsedPartName = partNameFromMesh(mesh);
    if (!parsedPartName.empty()) {
      result.meshes.partNames.push_back(parsedPartName);
    } else if (parsed.parts.size() == 1) {
      result.meshes.partNames.push_back(group.name);
    } else {
      result.meshes.partNames.push_back("Part " + std::to_string(partIndex + 1));
    }

    std::array<double, 3> parsedColor = {0.0, 0.0, 0.0};
    const bool hasColor = partColorFromMesh(mesh, parsedColor);
    result.meshes.partColors.push_back(parsedColor);
    result.meshes.partHasColors.push_back(hasColor);
    group.partIndices.push_back(firstPart + partIndex);
  }

  result.meshes.groups.push_back(std::move(group));
}

void addCompanionVolume(MeshLoadResult& result) {
  std::string path;
  for (const LoadedVolume& loaded : result.volumes) {
    if (loaded.volume.kind == VolumeKind::Intensity)
      return;
    if (path.empty())
      path = volumeBeside(loaded.path);
  }
  if (path.empty())
    return;
  if (auto volume = parser::niftiIntensity(path))
    appendFile(result, path, {{}, nullptr, std::move(volume)});
}

void overlayGroups(LoadedMeshes& meshes) {
  if (meshes.groups.size() < 2) {
    return;
  }
  MeshGroup merged;
  for (const MeshGroup& group : meshes.groups) {
    merged.name += (merged.name.empty() ? "" : " + ") + group.name;
    merged.partIndices.insert(
        merged.partIndices.end(), group.partIndices.begin(), group.partIndices.end());
  }
  // A later file can make an earlier prefix ambiguous. Start from the name in each mesh.
  std::map<std::string, size_t> partsPerFile;
  std::map<std::string, std::set<std::string>> pathsByFilename;
  std::map<std::string, std::vector<size_t>> partsByName;
  for (const size_t part : merged.partIndices) {
    const auto& file = meshes.names[part];
    if (++partsPerFile[file] == 1)
      pathsByFilename[basenameOf(file)].insert(file);
    partsByName[partNameFromMesh(meshes.meshes[part])].push_back(part);
  }
  for (const auto& [name, parts] : partsByName) {
    for (const size_t part : parts) {
      const auto& file = meshes.names[part];
      if (partsPerFile.at(file) == 1 && (name.empty() || parts.size() == 1))
        continue;
      const auto& paths = pathsByFilename.at(basenameOf(file));
      const auto prefix = file.substr(sharedDirectoryLength(paths)) + " · ";
      auto& display = meshes.partNames[part];
      if (!name.empty())
        display = prefix + name;
      else if (display.rfind(prefix, 0) != 0 && display != basenameOf(file))
        display.insert(0, prefix);
    }
  }
  meshes.groups = {std::move(merged)};
}
