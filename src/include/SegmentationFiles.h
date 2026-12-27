#pragma once

#include <array>
#include <map>
#include <optional>
#include <string>

// The files that accompany a segmentation, found by name in its directory.

// segmentation.nii.gz pairs with volume.nii.gz or volume.nii, and a name around the word
// carries over: p1_segmentation.nii pairs with p1_volume.nii. Empty without such a file.
std::string volumeBeside(const std::string& segmentation);

struct LabelStyle {
  std::string name;
  std::optional<std::array<double, 3>> color;
};

// The rows of segmentation.csv by label value. Its header names the columns: label, and
// optionally name and red, green and blue from 0 to 255. Rows without a whole-number label
// are skipped, as is everything from a quote that never closes. Empty without such a file.
std::map<long long, LabelStyle> labelsBeside(const std::string& segmentation);
