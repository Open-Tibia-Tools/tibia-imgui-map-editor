#pragma once
#include "Domain/ChunkedMap.h"
#include <filesystem>
#include <string>

namespace MapEditor::IO {

/**
 * Writes waypoint data to XML format.
 */
class WaypointXmlWriter {
public:
    /**
     * Write waypoints.xml file.
     * Writes an empty <waypoints/> document when the map has no waypoints so stale files are cleared.
     * @param path Output file path
     * @param map Map containing waypoint data
     * @param error_out Optional output error message on failure
     * @return true on success
     */
    static bool write(
        const std::filesystem::path& path,
        const Domain::ChunkedMap& map,
        std::string* error_out = nullptr
    );

private:
    WaypointXmlWriter() = delete;
};

} // namespace MapEditor::IO
