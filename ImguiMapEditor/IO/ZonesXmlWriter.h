#pragma once

#include "Domain/ChunkedMap.h"
#include <filesystem>

namespace MapEditor::IO {

class ZonesXmlWriter {
public:
  static bool write(const std::filesystem::path &path,
                    const Domain::ChunkedMap &map);

private:
  ZonesXmlWriter() = delete;
};

} // namespace MapEditor::IO
