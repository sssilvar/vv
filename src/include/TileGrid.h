#pragma once
#include <algorithm>
#include <cstddef>

// Columns of a grid of count cells in width x height that leave each cell the most room
// in its shorter direction; on a tie, the one with fewer empty cells.
inline std::size_t adaptiveGridCols(std::size_t count, int width, int height) {
  std::size_t bestCols = 1;
  std::size_t bestEmpty = count;
  double bestSize = 0.0;
  for (std::size_t cols = 1; cols <= count; ++cols) {
    const std::size_t rows = 1 + (count - 1) / cols;
    const double size =
        std::min(static_cast<double>(std::max(1, width)) / static_cast<double>(cols),
                 static_cast<double>(std::max(1, height)) / static_cast<double>(rows));
    const std::size_t empty = (cols - count % cols) % cols;
    if (size > bestSize || (size == bestSize && empty <= bestEmpty)) {
      bestCols = cols;
      bestEmpty = empty;
      bestSize = size;
    }
  }
  return bestCols;
}
