#include "MeshParser.h"

#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>
#include <vtkCellArray.h>
#include <vtkFloatArray.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>

static std::string trim(const std::string& str) {
  size_t first = str.find_first_not_of(" \t\n\r\f\v");
  if (first == std::string::npos)
    return "";
  size_t last = str.find_last_not_of(" \t\n\r\f\v");
  return str.substr(first, (last - first + 1));
}

// CARTO writes names in Latin-1 (e.g. "\xb5Bi" for µBi); VTK and Qt expect UTF-8.
static std::string latin1ToUtf8(const std::string& in) {
  std::string out;
  for (const char c : in) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x80) {
      out += c;
    } else {
      out += static_cast<char>(0xC0 | u >> 6);
      out += static_cast<char>(0x80 | (u & 0x3F));
    }
  }
  return out;
}

parser::Result parser::carto(const std::string& filename) {
  std::ifstream file(filename);
  if (!file)
    return {};

  vtkNew<vtkPoints> points;
  vtkNew<vtkCellArray> triangles;
  vtkNew<vtkFloatArray> normals;
  normals->SetName("Normals");
  normals->SetNumberOfComponents(3);
  vtkNew<vtkFloatArray> groups;
  groups->SetName("GroupID");
  std::vector<std::string> colorNames;
  std::vector<std::vector<double>> colorRows;

  std::string section;
  std::string line;
  while (std::getline(file, line)) {
    line = trim(line);
    if (line.empty() || line[0] == ';')
      continue;
    if (line.size() > 2 && line.front() == '[' && line.back() == ']') {
      section = line;
      continue;
    }
    if (line.rfind("ColorsNames", 0) == 0) {
      std::istringstream iss(line.substr(line.find('=') + 1));
      std::string name;
      while (iss >> name)
        colorNames.push_back(latin1ToUtf8(name));
    } else if (section == "[VerticesSection]" || section == "[TrianglesSection]") {
      if (const size_t pos = line.find(" = "); pos != std::string::npos)
        line[pos + 1] = ' ';
      std::istringstream fields(line);
      long long index;
      double nx, ny, nz;
      int group;
      if (section == "[VerticesSection]") {
        double x, y, z;
        if (fields >> index >> x >> y >> z >> nx >> ny >> nz >> group) {
          points->InsertNextPoint(x, y, z);
          normals->InsertNextTuple3(nx, ny, nz);
          groups->InsertNextValue(static_cast<float>(group));
        }
      } else {
        int a, b, c;
        if (fields >> index >> a >> b >> c >> nx >> ny >> nz >> group) {
          const vtkIdType ids[] = {a, b, c};
          triangles->InsertNextCell(3, ids);
        }
      }
    } else if (section == "[VerticesColorsSection]") {
      std::istringstream iss(line.substr(line.find('=') + 1));
      std::vector<double> row;
      double v;
      while (iss >> v)
        row.push_back(v);
      if (row.size() == colorNames.size())
        colorRows.push_back(std::move(row));
    }
  }
  if (points->GetNumberOfPoints() == 0 || triangles->GetNumberOfCells() == 0)
    return {};

  vtkNew<vtkPolyData> poly;
  poly->SetPoints(points);
  poly->SetPolys(triangles);
  poly->GetPointData()->SetNormals(normals);
  poly->GetPointData()->AddArray(groups);
  // Vertex colors (per-map values): +-10000 flags missing data. A map with no
  // valid value adds no scalar array; the mesh itself is always kept.
  if (colorRows.size() == static_cast<size_t>(points->GetNumberOfPoints())) {
    for (size_t c = 0; c < colorNames.size(); ++c) {
      vtkNew<vtkFloatArray> colorArray;
      colorArray->SetName(colorNames[c].c_str());
      colorArray->SetNumberOfTuples(static_cast<vtkIdType>(colorRows.size()));
      bool anyValid = false;
      for (size_t i = 0; i < colorRows.size(); ++i) {
        const double v = colorRows[i][c];
        const bool valid = std::abs(v) != 10000.0;
        anyValid = anyValid || valid;
        colorArray->SetValue(static_cast<vtkIdType>(i),
                             valid ? static_cast<float>(v)
                                   : std::numeric_limits<float>::quiet_NaN());
      }
      if (anyValid)
        poly->GetPointData()->AddArray(colorArray);
    }
  }
  return {{poly}};
}
