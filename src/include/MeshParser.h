#pragma once

#include "Volume.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vtkDataSet.h>
#include <vtkSmartPointer.h>

class TemporalSource;

namespace parser {

struct Result {
  std::vector<vtkSmartPointer<vtkDataSet>> parts;
  std::shared_ptr<TemporalSource> temporal = nullptr;
  std::optional<Volume> volume = std::nullopt;
};

// nullopt means unrecognized. A recognized file with neither parts nor a volume failed to load.
std::optional<Result> parseFile(const std::string& filename);
std::optional<Result> tryJson(const std::string& filename);
Result dif(const std::string& filename);
Result xdmf(const std::string& filename);
Result vtkHdf(const std::string& filename);
Result legacyVtk(const std::string& filename);
Result vtkXml(const std::string& filename);
Result carto(const std::string& filename);
Result freeSurfer(const std::string& filename);
Result lsDyna(const std::string& filename);
Result stl(const std::string& filename);
Result nifti(const std::string& filename);
// Empty for a label map, without the cost of its surfaces.
std::optional<Volume> niftiIntensity(const std::string& filename);

void setPartName(vtkDataSet* mesh, const std::string& name);
void setPartColor(vtkDataSet* mesh, double red, double green, double blue);
std::optional<int> hexColor(const std::string& hex);

} // namespace parser
