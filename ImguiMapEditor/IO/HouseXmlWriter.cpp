#include "HouseXmlWriter.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "IO/SidecarPathUtils.h"
#include <algorithm>
#include <pugixml.hpp>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace MapEditor::IO {
namespace {

bool isTileBlocking(const Domain::Tile* tile) {
    if (!tile || tile->isEmpty()) {
        return true;
    }
    if (const auto* ground = tile->getGround()) {
        if (const auto* type = ground->getType(); type && type->isBlocking()) {
            return true;
        }
    }
    for (const auto& item : tile->getItems()) {
        if (item) {
            if (const auto* type = item->getType(); type && type->isBlocking()) {
                return true;
            }
        }
    }
    return false;
}

bool posLess(const Domain::Position& a, const Domain::Position& b) noexcept {
    if (a.z != b.z) return a.z < b.z;
    if (a.y != b.y) return a.y < b.y;
    return a.x < b.x;
}

size_t computeHouseSize(
    const Domain::ChunkedMap& map,
    const Domain::House& house,
    const std::unordered_map<uint32_t, size_t>* fallback_sizes
) {
    if (house.tiles.empty()) {
        if (!fallback_sizes) {
            return 0;
        }
        auto it = fallback_sizes->find(house.id);
        return (it != fallback_sizes->end()) ? it->second : 0;
    }

    std::vector<Domain::Position> unique_tiles = house.tiles;
    std::sort(unique_tiles.begin(), unique_tiles.end(), posLess);
    unique_tiles.erase(std::unique(unique_tiles.begin(), unique_tiles.end()),
                       unique_tiles.end());

    size_t count = 0;
    for (const auto& pos : unique_tiles) {
        const Domain::Tile* tile = map.getTile(pos);
        if (tile && tile->getHouseId() == house.id && !isTileBlocking(tile)) {
            ++count;
        }
    }
    return count;
}

} // namespace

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
        map.forEachTile([&fallback_sizes](const Domain::Tile* tile) {
            if (tile && tile->getHouseId() != 0 && !isTileBlocking(tile)) {
                fallback_sizes[tile->getHouseId()]++;
            }
        });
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
            computeHouseSize(map, *house, any_empty_tile_list ? &fallback_sizes : nullptr));
        if (house->is_guildhall) {
            node.append_attribute("guildhall") = true;
        }
        if (house->client_id > 0) {
            node.append_attribute("clientid") = house->client_id;
        }
        if (house->beds > 0) {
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
