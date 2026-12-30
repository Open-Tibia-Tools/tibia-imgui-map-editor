#pragma once

#include "Domain/ChunkedMap.h"
#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace MapEditor::IO {

struct HouseWriteOptions {
  bool omit_zero_tile_houses = true;
  std::function<bool()> is_cancelled;
};

struct HouseWriteResult {
  bool success = false;
  std::string error;
  size_t houses_written = 0;
  size_t omitted_zero_tile_houses = 0;
  std::vector<std::string> warnings;
};

/**
 * Writes house data to XML format.
 */
class HouseXmlWriter {
public:
  /**
   * Write houses.xml file with explicit options and structured diagnostics.
   */
  [[nodiscard]] static HouseWriteResult
  write(const std::filesystem::path &path, const Domain::ChunkedMap &map,
        const HouseWriteOptions &options);

  /**
   * Write houses.xml file using default options (omits 0-tile houses).
   */
  static bool write(const std::filesystem::path &path,
                    const Domain::ChunkedMap &map,
                    std::string *error_out = nullptr);

private:
  HouseXmlWriter() = delete;
};

} // namespace MapEditor::IO
