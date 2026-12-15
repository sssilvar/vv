#include "MeshParser.h"

#include "mesh_utils.h"

#include <filesystem>
#include <string_view>
#include <vtkFieldData.h>
#include <vtkFloatArray.h>
#include <vtkStringArray.h>

namespace parser {

std::optional<Result> parseFile(const std::string& filename) {
  // Keep the original recognition windows even though the probes share one read.
  const std::string bytes = readHeader(filename, 256);
  const auto header = std::string_view(bytes).substr(0, 200);
  if (header.find("xml") != std::string_view::npos && header.find("DIF") != std::string_view::npos)
    return dif(filename);

  const auto ext = std::filesystem::path(filename).extension();
  if (ext == ".xdmf" || ext == ".xmf")
    return xdmf(filename);
  if (endsWithIgnoreCase(filename, ".vtkhdf") && header.substr(0, 8) == "\x89HDF\r\n\x1a\n")
    return vtkHdf(filename);
  if (header.find("# vtk DataFile") != std::string_view::npos)
    return legacyVtk(filename);
  if (header.find("<VTKFile") != std::string_view::npos)
    return vtkXml(filename);

  const size_t first = header.find_first_not_of(" \t\r\n");
  if (first < 64 && (header[first] == '[' || header[first] == '{')) {
    if (auto json = tryJson(filename))
      return json;
  }
  if (header.find("#TriangulatedMeshVersion2.0") != std::string_view::npos)
    return carto(filename);
  // A FreeSurfer file may be named just ".pial", which path::extension treats as a stem.
  const size_t dot = filename.find_last_of('.');
  if (dot != std::string::npos) {
    const auto suffix = std::string_view(filename).substr(dot);
    if (suffix == ".pial" || suffix == ".surf" || suffix == ".white")
      return freeSurfer(filename);
  }
  if (bytes.find("*KEYWORD") != std::string::npos)
    return lsDyna(filename);
  if (endsWithIgnoreCase(filename, ".stl"))
    return stl(filename);
  if (endsWithIgnoreCase(filename, ".nii") || endsWithIgnoreCase(filename, ".nii.gz"))
    return nifti(filename);
  return std::nullopt;
}

void setPartName(vtkDataSet* mesh, const std::string& name) {
  if (name.empty())
    return;
  vtkNew<vtkStringArray> array;
  array->SetName("vv_part_name");
  array->InsertNextValue(name);
  mesh->GetFieldData()->AddArray(array);
}

void setPartColor(vtkDataSet* mesh, double red, double green, double blue) {
  vtkNew<vtkFloatArray> array;
  array->SetName("vv_part_color");
  array->SetNumberOfComponents(3);
  array->InsertNextTuple3(red, green, blue);
  mesh->GetFieldData()->AddArray(array);
}

std::optional<int> hexColor(const std::string& hex) {
  const size_t start = !hex.empty() && hex.front() == '#' ? 1u : 0u;
  if (hex.size() != start + 6 ||
      hex.find_first_not_of("0123456789abcdefABCDEF", start) != std::string::npos)
    return std::nullopt;
  return std::stoi(hex.substr(start), nullptr, 16);
}

} // namespace parser
