#include "MeshParser.h"

#include <iostream>
#include <vtkDataSetReader.h>
#include <vtkNew.h>
#include <vtkPolyData.h>
#include <vtkSTLReader.h>
#include <vtkXMLPolyDataReader.h>

namespace {

template <typename Reader>
parser::Result readMesh(Reader* reader, const std::string& filename, const char* format) {
  reader->SetFileName(filename.c_str());
  reader->Update();
  vtkDataSet* mesh = reader->GetOutput();
  if (!mesh || mesh->GetNumberOfPoints() == 0) {
    std::cerr << "Failed to read " << format << " file: " << filename << '\n';
    return {};
  }
  return {{mesh}};
}

} // namespace

parser::Result parser::legacyVtk(const std::string& filename) {
  vtkNew<vtkDataSetReader> reader;
  // Otherwise VTK keeps only the first attribute of each type per association.
  reader->ReadAllScalarsOn();
  reader->ReadAllVectorsOn();
  reader->ReadAllNormalsOn();
  reader->ReadAllTensorsOn();
  reader->ReadAllColorScalarsOn();
  reader->ReadAllTCoordsOn();
  reader->ReadAllFieldsOn();
  return readMesh(reader.GetPointer(), filename, "VTK");
}

parser::Result parser::vtkXml(const std::string& filename) {
  vtkNew<vtkXMLPolyDataReader> reader;
  return readMesh(reader.GetPointer(), filename, "VTK");
}

parser::Result parser::stl(const std::string& filename) {
  vtkNew<vtkSTLReader> reader;
  return readMesh(reader.GetPointer(), filename, "STL");
}
