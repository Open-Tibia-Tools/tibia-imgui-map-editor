#include "WaypointXmlReader.h"
#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <spdlog/spdlog.h>
#include <string>
#include <unordered_set>

namespace MapEditor {
namespace IO {

WaypointXmlReader::Result WaypointXmlReader::read(const std::filesystem::path& path,
                                                  Domain::ChunkedMap& map) {
    Result result;
    pugi::xml_document doc;

    pugi::xml_node root = XmlUtils::loadXmlFile(path, "waypoints", doc, result.error);
    if (!root) {
        return result;
    }

    std::unordered_set<std::string> seen_names_lower;
    for (const auto& existing : map.getWaypoints()) {
        seen_names_lower.insert(Utils::toLowerAscii(existing.name));
    }

    const std::string path_utf8 = Utils::fromUtf8Path(path);
    for (pugi::xml_node wpNode : root.children("waypoint")) {
        const std::string name = wpNode.attribute("name").as_string();
        if (name.empty()) {
            spdlog::warn("Waypoint with empty name in '{}', skipping", path_utf8);
            continue;
        }

        const int raw_x = wpNode.attribute("x").as_int(0);
        const int raw_y = wpNode.attribute("y").as_int(0);
        const int raw_z = wpNode.attribute("z").as_int(0);

        if (raw_x == 0 || raw_y == 0 || raw_z < 0 || raw_z > 15) {
            spdlog::warn("Waypoint '{}' has invalid position ({},{},{}), skipping",
                         name, raw_x, raw_y, raw_z);
            continue;
        }

        const std::string lower_name = Utils::toLowerAscii(name);
        if (!seen_names_lower.insert(lower_name).second) {
            spdlog::warn("Duplicate waypoint name '{}' in '{}', skipping", name, path_utf8);
            continue;
        }

        map.addWaypoint(name, Domain::Position(raw_x, raw_y, static_cast<int16_t>(raw_z)));
        result.waypoints_loaded++;
    }

    result.success = true;
    spdlog::info("Loaded {} waypoints from {}", result.waypoints_loaded, path_utf8);
    return result;
}

} // namespace IO
} // namespace MapEditor
