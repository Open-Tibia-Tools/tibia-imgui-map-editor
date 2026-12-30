#pragma once
#include "Domain/ChunkedMap.h"
#include <filesystem>
#include <string>
#include <vector>

namespace MapEditor {
namespace IO {

class WaypointXmlReader {
public:
    struct Result {
        bool success = false;
        std::string error;
        std::vector<std::string> warnings;
        int waypoints_loaded = 0;
    };

    static Result read(const std::filesystem::path& path, Domain::ChunkedMap& map);
};

} // namespace IO
} // namespace MapEditor
