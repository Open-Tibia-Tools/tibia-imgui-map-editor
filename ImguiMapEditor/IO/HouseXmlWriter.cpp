#include "HouseXmlWriter.h"
#include "Domain/HouseMetrics.h"
#include "IO/SidecarPathUtils.h"
#include <algorithm>
#include <pugixml.hpp>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace MapEditor::IO {

bool HouseXmlWriter::write(
    const std::filesystem::path& path,
    const Domain::ChunkedMap& map,
    std::string* error_out
) {
    if (path.empty()) {
        if (error_out) {
            *error_out = "House XML output path is empty";
        }
        return false;
    }

    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            if (error_out) {
                *error_out = "Failed to create directory '" + fromUtf8Path(parent) +
                             "': " + ec.message();
            }
            return false;
        }
    }

    pugi::xml_document doc;
    pugi::xml_node decl = doc.prepend_child(pugi::node_declaration);
    if (!decl) {
        if (error_out) {
            *error_out = "Failed to create XML declaration for '" + fromUtf8Path(path) + "'";
        }
        return false;
    }
    decl.append_attribute("version") = "1.0";
    decl.append_attribute("encoding") = "UTF-8";

    pugi::xml_node root = doc.append_child("houses");
    if (!root) {
        if (error_out) {
            *error_out = "Failed to create <houses> root node for '" + fromUtf8Path(path) + "'";
        }
        return false;
    }

    std::vector<const Domain::House*> sorted_houses;
    const auto& houses = map.getHouses();
    sorted_houses.reserve(houses.size());
    bool any_empty_tile_list = false;
    for (const auto& [id, house] : houses) {
        if (!house) continue;
        sorted_houses.push_back(house.get());
        if (house->tiles.empty()) {
            any_empty_tile_list = true;
        }
    }
    std::sort(sorted_houses.begin(), sorted_houses.end(),
              [](const Domain::House* a, const Domain::House* b) {
                  return a->id < b->id;
              });

    std::unordered_map<uint32_t, size_t> fallback_sizes;
    if (any_empty_tile_list) {
        fallback_sizes = Domain::computeFallbackHouseWalkableSizes(map);
    }

    for (const Domain::House* house : sorted_houses) {
        pugi::xml_node node = root.append_child("house");
        node.append_attribute("houseid") = house->id;
        node.append_attribute("name") = house->name.c_str();
        node.append_attribute("entryx") = house->entry_position.x;
        node.append_attribute("entryy") = house->entry_position.y;
        node.append_attribute("entryz") = static_cast<int>(house->entry_position.z);
        node.append_attribute("rent") = house->rent;
        node.append_attribute("townid") = house->town_id;
        node.append_attribute("size") = static_cast<unsigned long long>(
            Domain::computeHouseWalkableSize(
                map, *house, any_empty_tile_list ? &fallback_sizes : nullptr));
        if (house->is_guildhall) {
            node.append_attribute("guildhall") = true;
        }
        if (house->client_id > 0) {
            node.append_attribute("clientid") = house->client_id;
        }
        if (house->beds >= 0) {
            node.append_attribute("beds") = house->beds;
        }
    }

    if (!doc.save_file(path.c_str(), "\t", pugi::format_default, pugi::encoding_utf8)) {
        if (error_out) {
            *error_out = "Failed to write house XML to '" + fromUtf8Path(path) + "'";
        }
        return false;
    }

    return true;
}

} // namespace MapEditor::IO
