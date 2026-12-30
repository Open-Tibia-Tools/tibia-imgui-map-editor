#pragma once

#include "Domain/ChunkedMap.h"
#include <filesystem>
#include <string>
#include <vector>

namespace MapEditor::IO {

class ZonesXmlReader {
public:
  struct Result {
    bool success = false;
    std::string error;
    std::vector<std::string> warnings;
    size_t zones_loaded = 0;
  };

  static Result read(const std::filesystem::path &path, Domain::ChunkedMap &map);

private:
  ZonesXmlReader() = delete;
};

} // namespace MapEditor::IO
