#include "MeshParser.h"
#include "TemporalSource.h"

#include <iostream>
#include <vtkHDFReader.h>
#include <vtkInformation.h>
#include <vtkSmartPointer.h>
#include <vtkStreamingDemandDrivenPipeline.h>

parser::Result parser::vtkHdf(const std::string& filename) {
  vtkSmartPointer<vtkHDFReader> reader = vtkSmartPointer<vtkHDFReader>::New();
  reader->SetFileName(filename.c_str());
  if (!reader->CanReadFile(filename.c_str())) {
    std::cerr << "Not a readable VTKHDF file: " << filename << '\n';
    return {};
  }
  reader->UpdateInformation();

  // Collect the available time steps (if any) from the pipeline.
  std::vector<double> timeValues;
  if (vtkInformation* outInfo = reader->GetOutputInformation(0)) {
    if (outInfo->Has(vtkStreamingDemandDrivenPipeline::TIME_STEPS())) {
      const int n = outInfo->Length(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
      double* values = outInfo->Get(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
      timeValues.assign(values, values + n);
    }
  }

  // Read the first step for display.
  reader->Update();
  auto* output = vtkDataSet::SafeDownCast(reader->GetOutputDataObject(0));
  if (!output || output->GetNumberOfPoints() == 0) {
    std::cerr << "Failed to read VTKHDF dataset: " << filename << '\n';
    return {};
  }

  // Persistent dataset the mappers point at; playback shallow-copies new frames in.
  vtkSmartPointer<vtkDataSet> mesh;
  mesh.TakeReference(vtkDataSet::SafeDownCast(output->NewInstance()));
  mesh->ShallowCopy(output);
  if (timeValues.size() < 2)
    return {{mesh}};

  auto source = std::make_shared<VTKHDFTemporalSource>();
  source->init(reader, std::move(timeValues));
  return {{mesh}, std::move(source)};
}
