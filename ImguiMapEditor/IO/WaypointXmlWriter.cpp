#include "WaypointXmlWriter.h"
#include "Utils/PathUtf8.h"
#include <pugixml.hpp>
#include <system_error>

namespace MapEditor::IO {

bool WaypointXmlWriter::write(
    const std::filesystem::path& path,
    const Domain::ChunkedMap& map,
    std::string* error_out,
    const std::function<bool()>& is_cancelled
) {
    if (is_cancelled && is_cancelled()) {
        if (error_out) {
            *error_out = "Cancelled";
        }
        return false;
    }
    if (path.empty()) {
        if (error_out) {
            *error_out = "Waypoint XML output path is empty";
        }
        return false;
    }

    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            if (error_out) {
                *error_out = "Failed to create directory '" + Utils::fromUtf8Path(parent) +
                             "': " + Utils::formatErrorCode(ec);
            }
            return false;
        }
    }

    pugi::xml_document doc;
    pugi::xml_node decl = doc.prepend_child(pugi::node_declaration);
    if (!decl) {
        if (error_out) {
            *error_out = "Failed to create XML declaration for '" + Utils::fromUtf8Path(path) + "'";
        }
        return false;
    }
    decl.append_attribute("version") = "1.0";
    decl.append_attribute("encoding") = "UTF-8";

    pugi::xml_node root = doc.append_child("waypoints");
    if (!root) {
        if (error_out) {
            *error_out = "Failed to create <waypoints> root node for '" + Utils::fromUtf8Path(path) + "'";
        }
        return false;
    }

    size_t wp_iter = 0u;
    for (const auto& wp : map.getWaypoints()) {
        if ((wp_iter++ & 0x3Fu) == 0u && is_cancelled && is_cancelled()) {
            if (error_out) {
                *error_out = "Cancelled";
            }
            return false;
        }
        if (wp.position.x <= 0 || wp.position.y <= 0) {
            continue;
        }
        pugi::xml_node wpNode = root.append_child("waypoint");
        wpNode.append_attribute("name") = wp.name.c_str();
        wpNode.append_attribute("x") = wp.position.x;
        wpNode.append_attribute("y") = wp.position.y;
        wpNode.append_attribute("z") = static_cast<int>(wp.position.z);
    }

    if (is_cancelled && is_cancelled()) {
        if (error_out) {
            *error_out = "Cancelled";
        }
        return false;
    }
    if (!doc.save_file(path.c_str(), "\t", pugi::format_default, pugi::encoding_utf8)) {
        if (error_out) {
            *error_out = "Failed to write waypoints XML to '" + Utils::fromUtf8Path(path) + "'";
        }
        return false;
    }
    return true;
}

} // namespace MapEditor::IO
