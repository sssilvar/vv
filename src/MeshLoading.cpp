#include "MeshLoading.h"

#include "TemporalSource.h"
#include "mesh_utils.h"

#include <array>
#include <filesystem>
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
    const auto& parsedMeshes = parsed->parts;
    if (parsedMeshes.empty() && !parsed->volume) {
      result.exitCode = 3;
      if (result.error.empty())
        result.error = "Failed to parse mesh: " + filename;
      return result;
    }

    const size_t firstPart = result.meshes.meshes.size();
    if (parsed->volume) {
      result.volumes.push_back({std::move(*parsed->volume), basenameOf(filename), firstPart});
    }
    if (parsedMeshes.empty()) {
      continue; // a volume without surfaces shows only in the slice views
    }
    if (!result.temporal && parsed->temporal && parsed->temporal->playable()) {
      result.temporal = std::move(parsed->temporal);
      result.temporalMesh = firstPart;
    }

    MeshGroup group;
    group.name = basenameOf(filename);

    for (size_t partIndex = 0; partIndex < parsedMeshes.size(); ++partIndex) {
      const auto& mesh = parsedMeshes[partIndex];
      const size_t globalIndex = result.meshes.meshes.size();
      result.meshes.meshes.push_back(mesh);
      result.meshes.names.push_back(filename);
      const std::string parsedPartName = partNameFromMesh(mesh);
      if (!parsedPartName.empty()) {
        result.meshes.partNames.push_back(parsedPartName);
      } else if (parsedMeshes.size() == 1) {
        result.meshes.partNames.push_back(group.name);
      } else {
        result.meshes.partNames.push_back("Part " + std::to_string(partIndex + 1));
      }

      std::array<double, 3> parsedColor = {0.0, 0.0, 0.0};
      const bool hasColor = partColorFromMesh(mesh, parsedColor);
      result.meshes.partColors.push_back(parsedColor);
      result.meshes.partHasColors.push_back(hasColor);
      group.partIndices.push_back(globalIndex);
    }

    result.meshes.groups.push_back(std::move(group));
  }

  result.ok = true;
  return result;
}

void overlayGroups(LoadedMeshes& meshes) {
  if (meshes.groups.size() < 2) {
    return;
  }
  MeshGroup merged;
  for (const MeshGroup& group : meshes.groups) {
    merged.name += (merged.name.empty() ? "" : " + ") + group.name;
    for (const size_t part : group.partIndices) {
      if (group.partIndices.size() > 1) {
        meshes.partNames[part] = group.name + " · " + meshes.partNames[part];
      }
      merged.partIndices.push_back(part);
    }
  }
  meshes.groups = {std::move(merged)};
}
