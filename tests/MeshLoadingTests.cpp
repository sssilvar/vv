#include "MeshLoading.h"
#include "SegmentationFiles.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vtkCellData.h>
#include <vtkDataArray.h>
#include <vtkFieldData.h>
#include <vtkImageData.h>
#include <vtkMatrix4x4.h>
#include <vtkNIFTIImageWriter.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkStringArray.h>

namespace {
// Legacy readers keep only the first SCALARS block per association unless told
// to read them all.
bool loadsEveryScalarBlock(const std::string& path) {
  {
    std::ofstream file(path);
    file << "# vtk DataFile Version 3.0\nMultiple scalar blocks regression\nASCII\n"
            "DATASET POLYDATA\nPOINTS 3 float\n0 0 0 1 0 0 0 1 0\nPOLYGONS 1 4\n3 0 1 2\n"
            "POINT_DATA 3\n"
            "SCALARS lat float 1\nLOOKUP_TABLE default\n0 1 2\n"
            "SCALARS phase float 1\nLOOKUP_TABLE default\n3 4 5\n"
            "CELL_DATA 1\n"
            "SCALARS af_sources int 1\nLOOKUP_TABLE default\n1\n";
    file.close();
    if (!file) {
      return false;
    }
  }

  const MeshLoadResult result = loadMeshes({path});
  if (!result.ok || result.meshes.meshes.size() != 1) {
    return false;
  }
  vtkDataSet* mesh = result.meshes.meshes[0];
  return mesh->GetPointData()->GetArray("lat") && mesh->GetPointData()->GetArray("phase") &&
         mesh->GetCellData()->GetArray("af_sources");
}

// Content-recognized JSON wins over STL. A mesh with invalid geometry is still recognized.
bool recognizesJsonMeshes(const std::string& path) {
  const std::string stlPath = path + ".stl";
  std::ofstream(stlPath)
      << R"({"surface":{"vertices":[0,0,0,1,0,0,0,1,0],"indices":[0,1,2],)"
         R"("name":"part","color":[0,1,0]},"indices":[[1]],"colors":["#0000ff"]})";
  const auto result = loadMeshes({stlPath});
  std::remove(stlPath.c_str());
  if (!result.ok || result.meshes.partNames != std::vector<std::string>{"part"} ||
      !result.meshes.partHasColors[0] || result.meshes.partColors[0][1] != 1.0)
    return false;
  auto* labels = result.meshes.meshes[0]->GetPointData()->GetArray("vv_scalar");
  if (!labels || labels->GetTuple1(1) != 256.0)
    return false;

  std::ofstream(path) << R"({"unrelated":true})";
  if (loadMeshes({path}).exitCode != 2)
    return false;
  std::ofstream(path) << R"({"vertices":[],"indices":[]})";
  return loadMeshes({path}).exitCode == 3;
}

// sformScale stretches the sform's x axis; 0 makes it degenerate.
bool writeNifti(const std::string& path, int scalarType, double sformScale) {
  vtkNew<vtkImageData> image;
  image->SetDimensions(6, 6, 6);
  image->SetSpacing(2.0, 2.0, 2.0);
  image->AllocateScalars(scalarType, 1);
  for (int z = 0; z < 6; ++z) {
    for (int y = 0; y < 6; ++y) {
      for (int x = 0; x < 6; ++x) {
        const bool inner = x > 0 && x < 5 && y > 0 && y < 5 && z > 0 && z < 5;
        image->SetScalarComponentFromDouble(x, y, z, 0, inner ? (x < 3 ? 1.0 : 3.0) : 0.0);
      }
    }
  }
  vtkNew<vtkMatrix4x4> sform;
  sform->SetElement(0, 0, sformScale);
  sform->SetElement(0, 3, 100.0);
  vtkNew<vtkNIFTIImageWriter> writer;
  writer->SetInputData(image);
  writer->SetSFormMatrix(sform);
  writer->SetFileName(path.c_str());
  writer->Write();
  return writer->GetErrorCode() == 0;
}

// Each nonzero label becomes a named surface placed by the sform.
bool loadsNiftiLabelSurfaces(const std::string& path) {
  if (!writeNifti(path, VTK_UNSIGNED_CHAR, 1.0)) {
    return false;
  }
  const MeshLoadResult result = loadMeshes({path});
  if (!result.ok || result.meshes.partNames != std::vector<std::string>{"Label 1", "Label 3"}) {
    return false;
  }
  const double* bounds = result.meshes.meshes[0]->GetBounds();
  return bounds[0] > 100.0 && bounds[1] < 110.0 && result.volumes.size() == 1 &&
         result.volumes[0].volume.kind == VolumeKind::Labels &&
         result.volumes[0].volume.labels == std::vector<double>{1.0, 3.0} &&
         result.volumes[0].firstPart == 0;
}

// A label map 6 voxels wide and high with one value everywhere.
void writeFilledNifti(const std::string& path, int depth, double value) {
  vtkNew<vtkImageData> image;
  image->SetDimensions(6, 6, depth);
  image->AllocateScalars(VTK_UNSIGNED_CHAR, 1);
  image->GetPointData()->GetScalars()->Fill(value);
  vtkNew<vtkNIFTIImageWriter> writer;
  writer->SetInputData(image);
  writer->SetFileName(path.c_str());
  writer->Write();
}

// A label that fills the grid, or a grid one voxel thick, still gets a closed surface. A map
// without labels is rejected.
bool loadsNiftiLabelFillingGrid(const std::string& path) {
  for (const int depth : {6, 1}) {
    writeFilledNifti(path, depth, 2.0);
    const MeshLoadResult result = loadMeshes({path});
    if (!result.ok || result.meshes.partNames != std::vector<std::string>{"Label 2"} ||
        result.volumes[0].volume.labels != std::vector<double>{2.0}) {
      return false;
    }
    const double* bounds = result.meshes.meshes[0]->GetBounds();
    if (bounds[0] != -0.5 || bounds[1] != 5.5 || bounds[4] != -0.5 || bounds[5] != depth - 0.5) {
      return false;
    }
  }
  writeFilledNifti(path, 6, 0.0);
  return loadMeshes({path}).exitCode == 3;
}

// Other volumes load as a voxel grid alone, with no mesh or group.
bool loadsNiftiIntensityVolume(const std::string& path) {
  if (!writeNifti(path, VTK_FLOAT, 1.0)) {
    return false;
  }
  const MeshLoadResult result = loadMeshes({path});
  return result.ok && result.meshes.meshes.empty() && result.meshes.groups.empty() &&
         result.volumes.size() == 1 && result.volumes[0].volume.kind == VolumeKind::Intensity &&
         result.volumes[0].volume.toWorld->GetElement(0, 3) == 100.0;
}

// A degenerate sform cannot place the volume, which then keeps its voxel coordinates.
bool ignoresDegenerateNiftiSform(const std::string& path) {
  if (!writeNifti(path, VTK_FLOAT, 0.0)) {
    return false;
  }
  const MeshLoadResult result = loadMeshes({path});
  return result.ok && result.volumes.size() == 1 &&
         result.volumes[0].volume.toWorld->Determinant() == 1.0;
}

// Values that hardly compress, so half of a .nii.gz still holds the header and some voxels.
bool writeTruncatedNifti(const std::string& path) {
  vtkNew<vtkImageData> image;
  image->SetDimensions(16, 16, 16);
  image->AllocateScalars(VTK_FLOAT, 1);
  auto* values = static_cast<float*>(image->GetScalarPointer());
  for (int i = 0; i < 4096; ++i) {
    values[i] = std::sin(static_cast<float>(i * i));
  }
  vtkNew<vtkNIFTIImageWriter> writer;
  writer->SetInputData(image);
  writer->SetFileName(path.c_str());
  writer->Write();
  if (writer->GetErrorCode() != 0 || !loadMeshes({path}).ok) {
    return false;
  }
  std::filesystem::resize_file(path, std::filesystem::file_size(path) / 2);
  return true;
}

bool rejectsTruncatedNifti(const std::string& prefix) {
  for (const std::string suffix : {"_cut.nii", "_cut.nii.gz"}) {
    const std::string path = prefix + suffix;
    const bool rejected = writeTruncatedNifti(path) && loadMeshes({path}).exitCode == 3;
    std::remove(path.c_str());
    if (!rejected) {
      return false;
    }
  }
  return true;
}

// A segmentation brings the volume beside it and takes names and colors from its CSV.
bool findsSegmentationCompanions(const std::string& prefix) {
  const std::string labels = prefix + "_segmentation.nii";
  const std::string csv = prefix + "_segmentation.csv";
  const std::string volume = prefix + "_volume.nii.gz";
  if (!writeNifti(labels, VTK_UNSIGNED_CHAR, 1.0) || !writeNifti(volume, VTK_FLOAT, 1.0)) {
    return false;
  }
  std::ofstream(csv) << "\xEF\xBB\xBFlabel,name,red,green,blue,mesh\r\n"
                        "1,\"Atrium, \"\"left\"\"\",255,0,51,mesh_1\r\n"
                        "3,,,,,mesh_2\r\n"
                        "bad,skipped\r\n";
  MeshLoadResult result = loadMeshes({labels});
  const bool labeled =
      result.ok && result.volumes.size() == 1 &&
      result.meshes.partNames == std::vector<std::string>{"Atrium, \"left\"", "Label 3"} &&
      result.meshes.partHasColors == std::vector<bool>{true, false} &&
      std::abs(result.meshes.partColors[0][0] - 1.0) < 1e-6 &&
      std::abs(result.meshes.partColors[0][2] - 0.2) < 1e-6;

  // Once: a second call finds an intensity volume already there.
  addCompanionVolume(result);
  addCompanionVolume(result);
  const bool found = result.volumes.size() == 2 &&
                     result.volumes[1].volume.kind == VolumeKind::Intensity &&
                     result.meshes.groups.size() == 1;

  // A companion that is not a readable volume leaves the segmentation alone.
  std::ofstream(volume) << "not NIfTI";
  result = loadMeshes({labels});
  addCompanionVolume(result);
  bool unreadable = result.ok && result.volumes.size() == 1;
  if (!writeTruncatedNifti(volume)) {
    return false;
  }
  addCompanionVolume(result);
  unreadable = unreadable && result.volumes.size() == 1;

  // Nor does a companion that turns out to be a label map.
  if (!writeNifti(volume, VTK_UNSIGNED_CHAR, 1.0)) {
    return false;
  }
  addCompanionVolume(result);
  const bool notIntensity = result.volumes.size() == 1 && !parser::niftiIntensity(volume) &&
                            parser::nifti(volume).parts.size() == 2;
  for (const std::string& path : {labels, csv, volume}) {
    std::remove(path.c_str());
  }
  return labeled && found && unreadable && notIntensity;
}

// A quoted field runs across lines, and a quote inside a field is only a character.
bool readsQuotedCsvRecords(const std::string& prefix) {
  const std::string csv = prefix + "_labels.csv";
  std::ofstream(csv) << "label,name,notes,red,green,blue\n"
                        "1,\"Left\r\natrium\",\"multi\n2,two,xyz\",255,0,51\n"
                        "3,5\" graft,,,,\n"
                        "4,\"never closed,,,,\n"
                        "5,lost,,,,\n";
  const auto labels = labelsBeside(prefix + "_labels.nii");
  std::remove(csv.c_str());
  return labels.size() == 2 && labels.at(1).name == "Left atrium" && labels.at(1).color &&
         labels.at(3).name == "5\" graft";
}

// Parts named the same in several files get their file as a prefix, also when a file joins
// later. Other single-part files keep their name.
bool prefixesSharedPartNames(const std::string& prefix) {
  const std::vector<std::string> paths{prefix + "_a.nii", prefix + "_b.nii", prefix + "_c.nii"};
  const std::string other = prefix + "_other.nii";
  for (const std::string& path : paths) {
    writeFilledNifti(path, 6, 1.0);
  }
  writeFilledNifti(other, 6, 2.0);
  MeshLoadResult result = loadMeshes({paths[0], other, paths[1]});
  if (!result.ok) {
    return false;
  }
  overlayGroups(result.meshes);
  appendFile(result, paths[2], parser::nifti(paths[2]));
  overlayGroups(result.meshes);

  const std::string file = prefix.substr(prefix.find_last_of("/\\") + 1);
  std::vector<std::string> names{
      file + "_a.nii · Label 1", "Label 2", file + "_b.nii · Label 1", file + "_c.nii · Label 1"};
  const bool distinct = result.meshes.partNames == names;

  // A later file can also share a filename with a part that already has a prefix.
  const auto mask = parser::nifti(paths[0]);
  appendFile(result, "case/gt/segmentation.nii", mask);
  overlayGroups(result.meshes);
  appendFile(result, "case/pred/segmentation.nii", mask);
  overlayGroups(result.meshes);
  for (const std::string& path : paths) {
    std::remove(path.c_str());
  }
  std::remove(other.c_str());
  names.emplace_back("gt/segmentation.nii · Label 1");
  names.emplace_back("pred/segmentation.nii · Label 1");
  return distinct && result.meshes.partNames == names;
}

// Overlaid files share one group; parts of multipart files keep their file as a prefix.
bool overlaysFilesInOneGroup(const std::string& labelPath, const std::string& meshPath) {
  if (!writeNifti(labelPath, VTK_UNSIGNED_CHAR, 1.0)) {
    return false;
  }
  MeshLoadResult result = loadMeshes({labelPath, meshPath});
  if (!result.ok) {
    return false;
  }
  overlayGroups(result.meshes);

  const std::string labelName = labelPath.substr(labelPath.find_last_of("/\\") + 1);
  const std::string meshName = meshPath.substr(meshPath.find_last_of("/\\") + 1);
  const std::vector<std::string> names{
      labelName + " · Label 1", labelName + " · Label 3", meshName};
  if (result.meshes.groups.size() != 1 ||
      result.meshes.groups[0].partIndices != std::vector<size_t>{0, 1, 2} ||
      result.meshes.groups[0].name != labelName + " + " + meshName ||
      result.meshes.partNames != names) {
    return false;
  }

  // A file added later joins the group and leaves the names there alone.
  const auto parsed = parser::parseFile(meshPath);
  if (!parsed) {
    return false;
  }
  appendFile(result, "added.vtk", *parsed);
  overlayGroups(result.meshes);
  return result.meshes.groups.size() == 1 &&
         result.meshes.groups[0].partIndices == std::vector<size_t>{0, 1, 2, 3} &&
         std::equal(names.begin(), names.end(), result.meshes.partNames.begin()) &&
         result.meshes.partNames[3] == "added.vtk";
}
} // namespace

// The standard fixes main's parameters, so argv cannot be const.
// cppcheck-suppress constParameter
int main(int argc, char* argv[]) {
  if (argc != 2) {
    return 2;
  }
  const std::string path = argv[1];
  for (const int components : {2, 3, 4, 16}) {
    {
      std::ofstream file(path);
      file << "# vtk DataFile Version 3.0\nColor metadata regression\nASCII\n"
              "DATASET POLYDATA\nFIELD FieldData 1\nvv_part_color "
           << components << " 1 double\n";
      for (int i = 0; i < components; ++i) {
        file << (i == 1 ? 1.0 : 0.0) << ' ';
      }
      file << "\nPOINTS 3 double\n0 0 0 1 0 0 0 1 0\nPOLYGONS 1 4\n3 0 1 2\n";
      file.close();
      if (!file) {
        return 2;
      }
    }

    const MeshLoadResult result = loadMeshes({path});
    if (!result.ok || result.meshes.meshes.size() != 1 ||
        result.meshes.meshes[0]->GetNumberOfPoints() != 3 ||
        result.meshes.meshes[0]->GetNumberOfCells() != 1 ||
        result.meshes.partHasColors.size() != 1 ||
        result.meshes.partHasColors[0] != (components == 3) ||
        (components == 3 && result.meshes.partColors[0] != std::array<double, 3>{0.0, 1.0, 0.0})) {
      std::cerr << "Incorrect mesh color handling for " << components << " components\n";
      std::remove(path.c_str());
      return 1;
    }
  }

  if (!recognizesJsonMeshes(path)) {
    std::cerr << "Incorrect JSON mesh recognition or metadata\n";
    std::remove(path.c_str());
    return 1;
  }
  if (!loadsEveryScalarBlock(path)) {
    std::cerr << "Legacy file with several SCALARS blocks lost an array\n";
    std::remove(path.c_str());
    return 1;
  }
  const std::string niftiPath = path + ".nii.gz";
  const bool niftiLabels =
      loadsNiftiLabelSurfaces(niftiPath) && loadsNiftiLabelFillingGrid(niftiPath);
  const bool niftiVolume = loadsNiftiIntensityVolume(niftiPath);
  const bool degenerateSform = ignoresDegenerateNiftiSform(niftiPath);
  const bool overlaid = overlaysFilesInOneGroup(niftiPath, path) && prefixesSharedPartNames(path);
  const bool companions = findsSegmentationCompanions(path);
  const bool quoted = readsQuotedCsvRecords(path);
  const bool truncated = rejectsTruncatedNifti(path);
  std::remove(niftiPath.c_str());
  if (!niftiLabels || !niftiVolume || !degenerateSform || !overlaid || !companions || !quoted ||
      !truncated) {
    std::cerr << "Incorrect NIfTI or overlay handling\n";
    std::remove(path.c_str());
    return 1;
  }
  return std::remove(path.c_str()) == 0 ? 0 : 1;
}
