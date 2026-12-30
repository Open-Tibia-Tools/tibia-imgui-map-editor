#pragma once

#include "Domain/ChunkedMap.h"
#include <filesystem>
#include <functional>
#include <string>

namespace MapEditor::IO {

class ZonesXmlWriter {
public:
  static bool write(const std::filesystem::path &path,
                    const Domain::ChunkedMap &map,
                    std::string *error_out = nullptr,
                    const std::function<bool()> &is_cancelled = nullptr);

private:
  ZonesXmlWriter() = delete;
};

} // namespace MapEditor::IO
