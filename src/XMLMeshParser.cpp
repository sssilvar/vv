#include "MeshParser.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <vtkCellArray.h>
#include <vtkFloatArray.h>
#include <vtkIntArray.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkSmartPointer.h>
#include <vtkXMLDataElement.h>
#include <vtkXMLUtilities.h>

template <typename Value> static std::vector<Value> valuesOf(vtkXMLDataElement* element) {
  const char* data = element->GetCharacterData();
  std::istringstream input(data ? data : "");
  std::vector<Value> values;
  Value value;
  while (input >> value)
    values.push_back(value);
  return values;
}

// Map names, in file order, from the "DxL map <name>" comment preceding each
// <Map_data> (e.g. "P-P Voltage (bi)"); vtkXMLUtilities drops comments.
static std::vector<std::string> ParseMapNames(const std::string& filename) {
  const std::string tag = "Data values at each vertex of DxL map ";
  std::vector<std::string> names;
  std::ifstream file(filename);
  std::string line;
  while (std::getline(file, line)) {
    const size_t start = line.find(tag);
    if (start == std::string::npos)
      continue;
    const size_t begin = start + tag.size();
    names.push_back(line.substr(begin, line.find(" -->", begin) - begin));
  }
  return names;
}

parser::Result parser::dif(const std::string& filename) {
  Result result;
  vtkSmartPointer<vtkXMLDataElement> root = vtkSmartPointer<vtkXMLDataElement>::Take(
      vtkXMLUtilities::ReadElementFromFile(filename.c_str()));
  if (!root) {
    std::cerr << "Failed to read XML: " << filename << '\n';
    return result;
  }
  vtkXMLDataElement* body = root->FindNestedElementWithName("DIFBody");
  if (!body)
    body = root;
  vtkXMLDataElement* vols = body->FindNestedElementWithName("Volumes");
  if (!vols) {
    std::cerr << "No <Volumes> in XML: " << filename << '\n';
    return result;
  }
  const std::vector<std::string> mapNames = ParseMapNames(filename);
  size_t mapIndex = 0;
  for (int i = 0; i < vols->GetNumberOfNestedElements(); ++i) {
    vtkXMLDataElement* vol = vols->GetNestedElement(i);
    if (std::string(vol->GetName()) != "Volume")
      continue;
    // Consumed before any skip so names stay aligned with their <Map_data>.
    vtkXMLDataElement* mapElem = vol->FindNestedElementWithName("Map_data");
    const std::string mapName =
        mapElem && mapIndex < mapNames.size() ? mapNames[mapIndex] : "Bipolar";
    mapIndex += mapElem ? 1 : 0;
    vtkXMLDataElement* vertsElem = vol->FindNestedElementWithName("Vertices");
    if (!vertsElem)
      continue;
    auto verts = valuesOf<double>(vertsElem);
    if (verts.size() % 3 != 0)
      continue;
    vtkNew<vtkPoints> pts;
    pts->SetNumberOfPoints(static_cast<vtkIdType>(verts.size() / 3));
    for (vtkIdType vi = 0; vi < static_cast<vtkIdType>(verts.size() / 3); ++vi) {
      const size_t vi3 = static_cast<size_t>(vi) * 3;
      pts->SetPoint(vi, verts[vi3], verts[vi3 + 1], verts[vi3 + 2]);
    }
    vtkXMLDataElement* polyElem = vol->FindNestedElementWithName("Polygons");
    if (!polyElem)
      continue;
    auto ids = valuesOf<vtkIdType>(polyElem);
    if (ids.size() % 3 != 0)
      continue;
    vtkNew<vtkCellArray> polysArr;
    vtkIdType tri[3];
    const bool oneBased = std::find(ids.begin(), ids.end(), 0) == ids.end();
    for (size_t j = 0; j < ids.size(); j += 3) {
      tri[0] = ids[j + 0] - (oneBased ? 1 : 0);
      tri[1] = ids[j + 1] - (oneBased ? 1 : 0);
      tri[2] = ids[j + 2] - (oneBased ? 1 : 0);
      polysArr->InsertNextCell(3, tri);
    }
    vtkNew<vtkPolyData> poly;
    poly->SetPoints(pts);
    poly->SetPolys(polysArr);

    if (const char* name = vol->GetAttribute("name"))
      setPartName(poly, name);
    if (const char* color = vol->GetAttribute("color")) {
      if (auto rgb = hexColor(color))
        setPartColor(poly, (*rgb >> 16) / 255.0, ((*rgb >> 8) & 255) / 255.0, (*rgb & 255) / 255.0);
    }

    vtkXMLDataElement* normElem = vol->FindNestedElementWithName("Normals");
    if (normElem) {
      auto n = valuesOf<double>(normElem);
      if (n.size() == verts.size()) {
        vtkNew<vtkFloatArray> an;
        an->SetName("Normals");
        an->SetNumberOfComponents(3);
        for (size_t j = 0; j < n.size(); j += 3)
          an->InsertNextTuple(n.data() + j);
        poly->GetPointData()->SetNormals(an);
        poly->GetPointData()->AddArray(an);
      }
    }

    // EnSite exports the DxL map values as <Map_data>; unnamed maps default to
    // "Bipolar" like volta-py.
    if (mapElem) {
      auto values = valuesOf<double>(mapElem);
      if (values.size() * 3 == verts.size()) {
        vtkNew<vtkFloatArray> mapArray;
        mapArray->SetName(mapName.c_str());
        mapArray->SetNumberOfTuples(static_cast<vtkIdType>(values.size()));
        for (vtkIdType vi = 0; vi < static_cast<vtkIdType>(values.size()); ++vi)
          mapArray->SetValue(vi, static_cast<float>(values[static_cast<size_t>(vi)]));
        poly->GetPointData()->AddArray(mapArray);
      }
    }

    // Per-vertex map status: 0 = good, 1 = scar, 2 = unsampled.
    vtkXMLDataElement* statusElem = vol->FindNestedElementWithName("Map_status");
    if (statusElem) {
      auto status = valuesOf<vtkIdType>(statusElem);
      if (status.size() * 3 == verts.size()) {
        vtkNew<vtkIntArray> statusArray;
        statusArray->SetName("Map_status");
        statusArray->SetNumberOfTuples(static_cast<vtkIdType>(status.size()));
        for (vtkIdType vi = 0; vi < static_cast<vtkIdType>(status.size()); ++vi)
          statusArray->SetValue(vi, static_cast<int>(status[static_cast<size_t>(vi)]));
        poly->GetPointData()->AddArray(statusArray);
      }
    }
    result.parts.push_back(poly);
  }
  return result;
}
