#include "MeshParser.h"

#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vtkByteSwap.h>
#include <vtkCellArray.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>

parser::Result parser::freeSurfer(const std::string& filename) {
  std::ifstream f(filename, std::ios::binary);
  if (!f) {
    std::cerr << "Could not open FreeSurfer surface file: " << filename << '\n';
    return {};
  }
  // Magic number: 3 bytes
  uint8_t magic[3];
  if (!f.read(reinterpret_cast<char*>(magic), 3) ||
      !(magic[0] == 255 && magic[1] == 255 && magic[2] == 254)) {
    std::cerr << "Not a FreeSurfer surface file (bad magic)" << '\n';
    return {};
  }
  std::string headerline;
  std::getline(f, headerline); // header line (may include 'created by...')
  std::getline(f, headerline); // second header line (blank)
  // Counts. Cross-check against the remaining file size so a corrupt header
  // cannot trigger a huge allocation or reads of garbage data.
  uint32_t nv, nt;
  if (!f.read(reinterpret_cast<char*>(&nv), 4) || !f.read(reinterpret_cast<char*>(&nt), 4)) {
    std::cerr << "Truncated FreeSurfer surface file: " << filename << '\n';
    return {};
  }
  vtkByteSwap::SwapBE(&nv);
  vtkByteSwap::SwapBE(&nt);
  const std::streamoff dataStart = f.tellg();
  f.seekg(0, std::ios::end);
  const std::streamoff fileEnd = f.tellg();
  f.seekg(dataStart, std::ios::beg);
  const uint64_t available = (fileEnd > dataStart) ? static_cast<uint64_t>(fileEnd - dataStart) : 0;
  const uint64_t needed = (static_cast<uint64_t>(nv) + static_cast<uint64_t>(nt)) * 12u;
  if (nv == 0 || nt == 0 || needed > available) {
    std::cerr << "Invalid FreeSurfer surface counts in " << filename << " (vertices=" << nv
              << ", triangles=" << nt << ")" << '\n';
    return {};
  }
  vtkNew<vtkPoints> pts;
  pts->SetNumberOfPoints(nv);
  for (uint32_t i = 0; i < nv; ++i) {
    float xyz[3];
    if (!f.read(reinterpret_cast<char*>(xyz), 12)) {
      std::cerr << "Truncated FreeSurfer surface file: " << filename << '\n';
      return {};
    }
    vtkByteSwap::SwapBERange(xyz, 3);
    pts->SetPoint(i, xyz);
  }
  vtkNew<vtkCellArray> tris;
  for (uint32_t i = 0; i < nt; ++i) {
    uint32_t tidx[3];
    if (!f.read(reinterpret_cast<char*>(tidx), 12)) {
      std::cerr << "Truncated FreeSurfer surface file: " << filename << '\n';
      return {};
    }
    vtkByteSwap::SwapBERange(tidx, 3);
    if (tidx[0] >= nv || tidx[1] >= nv || tidx[2] >= nv) {
      std::cerr << "FreeSurfer surface has out-of-range triangle index in " << filename << '\n';
      return {};
    }
    vtkIdType triangle[3] = {static_cast<vtkIdType>(tidx[0]),
                             static_cast<vtkIdType>(tidx[1]),
                             static_cast<vtkIdType>(tidx[2])};
    tris->InsertNextCell(3, triangle);
  }
  vtkNew<vtkPolyData> poly;
  poly->SetPoints(pts);
  poly->SetPolys(tris);
  return {{poly}};
}
