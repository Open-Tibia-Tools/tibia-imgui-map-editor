#include "WaypointXmlReader.h"
#include "IO/XmlUtils.h"
#include "Utils/PathUtf8.h"
#include <format>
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

    std::unordered_set<std::string> seen_names;
    for (const auto& existing : map.getWaypoints()) {
        seen_names.insert(existing.name);
    }

    const std::string path_utf8 = Utils::fromUtf8Path(path);
    auto pushWarn = [&](std::string msg) {
        spdlog::warn("{}", msg);
        result.warnings.push_back(std::move(msg));
    };

    for (pugi::xml_node wpNode : root.children("waypoint")) {
        const std::string name = wpNode.attribute("name").as_string();
        if (name.empty()) {
            pushWarn(std::format("WaypointXmlReader: Waypoint with empty name in '{}', skipping",
                                 path_utf8));
            continue;
        }

        const pugi::xml_attribute x_attr = wpNode.attribute("x");
        const pugi::xml_attribute y_attr = wpNode.attribute("y");
        const pugi::xml_attribute z_attr = wpNode.attribute("z");
        const auto parsed_x = x_attr ? parseInteger<int32_t>(x_attr.value()) : std::nullopt;
        const auto parsed_y = y_attr ? parseInteger<int32_t>(y_attr.value()) : std::nullopt;
        const auto parsed_z = z_attr ? parseInteger<int32_t>(z_attr.value()) : std::nullopt;

        if (!parsed_x || !parsed_y || !parsed_z ||
            *parsed_x <= 0 || *parsed_y <= 0 || *parsed_z < 0 || *parsed_z > 15) {
            pushWarn(std::format("WaypointXmlReader: Waypoint '{}' has invalid position ('{}','{}','{}') in '{}', skipping",
                                 name, x_attr ? x_attr.value() : "<missing>",
                                 y_attr ? y_attr.value() : "<missing>",
                                 z_attr ? z_attr.value() : "<missing>", path_utf8));
            continue;
        }

        if (!seen_names.insert(name).second) {
            pushWarn(std::format("WaypointXmlReader: Duplicate waypoint name '{}' in '{}', skipping",
                                 name, path_utf8));
            continue;
        }

        map.addWaypoint(name, Domain::Position(*parsed_x, *parsed_y, static_cast<int16_t>(*parsed_z)));
        result.waypoints_loaded++;
    }

    result.success = true;
    spdlog::info("Loaded {} waypoints from {}", result.waypoints_loaded, path_utf8);
    return result;
}

} // namespace IO
} // namespace MapEditor
