#include "SegmentationFiles.h"

#include "mesh_utils.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <vector>

namespace {

std::string withoutNiftiSuffix(const std::string& path) {
  for (const std::string suffix : {".nii.gz", ".nii"}) {
    if (endsWithIgnoreCase(path, suffix))
      return path.substr(0, path.size() - suffix.size());
  }
  return path;
}

// The next CSV record's trimmed fields; false at the end or when a quote never closes. A field
// that starts with a quote may hold commas, doubled quotes and line breaks, which become spaces.
bool readCsv(std::istream& file, std::vector<std::string>& fields) {
  fields.assign(1, {});
  bool quoted = false;
  std::string line;
  do {
    if (!std::getline(file, line))
      return false;
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (quoted)
      fields.back() += ' ';
    for (size_t i = 0; i < line.size(); ++i) {
      const bool blank = fields.back().find_first_not_of(" \t") == std::string::npos;
      if (line[i] == '"' && quoted && i + 1 < line.size() && line[i + 1] == '"')
        fields.back() += line[++i];
      else if (line[i] == '"' && (quoted || blank))
        quoted = !quoted;
      else if (line[i] == ',' && !quoted)
        fields.emplace_back();
      else
        fields.back() += line[i];
    }
  } while (quoted);
  for (std::string& field : fields) {
    field.erase(field.find_last_not_of(" \t") + 1);
    field.erase(0, field.find_first_not_of(" \t"));
  }
  return true;
}

std::optional<long long> wholeNumber(const std::string& text) {
  long long value = 0;
  const char* end = text.data() + text.size();
  const auto [last, error] = std::from_chars(text.data(), end, value);
  return error == std::errc() && last == end ? std::optional(value) : std::nullopt;
}

} // namespace

std::string volumeBeside(const std::string& segmentation) {
  const std::string word = "segmentation";
  std::string stem = withoutNiftiSuffix(segmentation);
  const size_t at = stem.rfind(word);
  if (at == std::string::npos || stem.find_first_of("/\\", at) != std::string::npos)
    return {};
  stem.replace(at, word.size(), "volume");
  for (const char* suffix : {".nii.gz", ".nii"}) {
    std::error_code error;
    if (std::filesystem::is_regular_file(stem + suffix, error))
      return stem + suffix;
  }
  return {};
}

std::map<long long, LabelStyle> labelsBeside(const std::string& segmentation) {
  std::map<long long, LabelStyle> labels;
  std::ifstream file(withoutNiftiSuffix(segmentation) + ".csv");
  if (file.peek() == 0xEF) // the byte order mark Excel writes
    file.ignore(3);
  std::vector<std::string> header;
  if (!readCsv(file, header))
    return labels;

  std::vector<std::string> row;
  while (readCsv(file, row)) {
    const auto field = [&](const char* column) {
      const auto at = static_cast<size_t>(
          std::distance(header.begin(), std::find(header.begin(), header.end(), column)));
      return at < std::min(header.size(), row.size()) ? row[at] : std::string();
    };
    const auto label = wholeNumber(field("label"));
    if (!label)
      continue;
    LabelStyle& style = labels[*label];
    style.name = field("name");
    std::array<double, 3> color{};
    const std::array<const char*, 3> channels{"red", "green", "blue"};
    bool colored = true;
    for (size_t i = 0; i < channels.size(); ++i) {
      const auto value = wholeNumber(field(channels[i]));
      colored = colored && value && *value >= 0 && *value <= 255;
      if (colored)
        color[i] = static_cast<double>(*value) / 255.0;
    }
    if (colored)
      style.color = color;
  }
  return labels;
}
