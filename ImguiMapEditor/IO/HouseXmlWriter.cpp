#include "HouseXmlWriter.h"
#include "Domain/Chunk.h"
#include "Domain/HouseMetrics.h"
#include "Domain/Tile.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <format>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace MapEditor::IO {

HouseWriteResult HouseXmlWriter::write(const std::filesystem::path &path,
                                       const Domain::ChunkedMap &map,
                                       const HouseWriteOptions &options) {
  HouseWriteResult result;
  if (path.empty()) {
    result.error = "House XML output path is empty";
    return result;
  }

  if (options.is_cancelled && options.is_cancelled()) {
    result.error = "Cancelled";
    return result;
  }

  const auto parent = path.parent_path();
  if (!parent.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec) {
      result.error = "Failed to create directory '" + Utils::fromUtf8Path(parent) +
                     "': " + Utils::formatErrorCode(ec);
      return result;
    }
  }

  pugi::xml_document doc;
  pugi::xml_node decl = doc.prepend_child(pugi::node_declaration);
  if (!decl) {
    result.error =
        "Failed to create XML declaration for '" + Utils::fromUtf8Path(path) + "'";
    return result;
  }
  decl.append_attribute("version") = "1.0";
  decl.append_attribute("encoding") = "UTF-8";

  pugi::xml_node root = doc.append_child("houses");
  if (!root) {
    result.error =
        "Failed to create <houses> root node for '" + Utils::fromUtf8Path(path) + "'";
    return result;
  }

  std::vector<const Domain::House *> sorted_houses;
  const auto &houses = map.getHouses();
  sorted_houses.reserve(houses.size());
  bool any_empty_tile_list = false;
  for (const auto &[id, house] : houses) {
    if (!house) continue;
    sorted_houses.push_back(house.get());
    if (house->tiles.empty()) {
      any_empty_tile_list = true;
    }
  }
  std::sort(sorted_houses.begin(), sorted_houses.end(),
            [](const Domain::House *a, const Domain::House *b) {
              return a->id < b->id;
            });

  // Single-pass scan over map tiles to compute exact actual tile count per house
  // (servers abort loadHousesXML on 0-tile houses) and walkable fallback size.
  std::unordered_map<uint32_t, size_t> actual_tile_counts;
  std::unordered_map<uint32_t, size_t> fallback_walkable_sizes;
  bool cancelled = false;
  if (options.omit_zero_tile_houses || any_empty_tile_list) {
    size_t chunk_iter = 0u;
    map.forEachChunk([&](const Domain::Chunk *chunk, int16_t) {
      if (cancelled || !chunk || chunk->isEmpty()) return;
      if ((chunk_iter++ & 0xFu) == 0u && options.is_cancelled &&
          options.is_cancelled()) {
        cancelled = true;
        return;
      }
      chunk->forEachTile([&](const Domain::Tile *tile) {
        if (!tile) return;
        const uint32_t hid = tile->getHouseId();
        if (hid == 0) return;
        ++actual_tile_counts[hid];
        if (!Domain::isHouseTileBlocking(tile)) {
          ++fallback_walkable_sizes[hid];
        }
      });
    });
  }
  if (cancelled || (options.is_cancelled && options.is_cancelled())) {
    result.error = "Cancelled";
    return result;
  }

  size_t house_iter = 0u;
  for (const Domain::House *house : sorted_houses) {
    if ((house_iter++ & 0x3Fu) == 0u && options.is_cancelled &&
        options.is_cancelled()) {
      result.error = "Cancelled";
      return result;
    }
    if (options.omit_zero_tile_houses) {
      const auto it = actual_tile_counts.find(house->id);
      const size_t tile_count = (it != actual_tile_counts.end()) ? it->second : 0u;
      if (tile_count == 0u) {
        ++result.omitted_zero_tile_houses;
        const std::string msg = std::format(
            "HouseXmlWriter: Omitted 0-tile house {} ('{}') (servers abort loadHousesXML on houses with no OTBM_HOUSETILE entries)",
            house->id, house->name);
        spdlog::warn("{}", msg);
        result.warnings.push_back(msg);
        continue;
      }
    }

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
            map, *house,
            any_empty_tile_list ? &fallback_walkable_sizes : nullptr));
    if (house->is_guildhall) {
      node.append_attribute("guildhall") = true;
    }
    if (house->client_id > 0) {
      node.append_attribute("clientid") = house->client_id;
    }
    if (house->beds >= 0) {
      node.append_attribute("beds") = house->beds;
    }
    ++result.houses_written;
  }

  if (options.is_cancelled && options.is_cancelled()) {
    result.error = "Cancelled";
    return result;
  }

  if (!doc.save_file(path.c_str(), "\t", pugi::format_default,
                     pugi::encoding_utf8)) {
    result.error = "Failed to write house XML to '" + Utils::fromUtf8Path(path) + "'";
    return result;
  }

  result.success = true;
  return result;
}

bool HouseXmlWriter::write(const std::filesystem::path &path,
                           const Domain::ChunkedMap &map,
                           std::string *error_out) {
  const HouseWriteResult res = write(path, map, HouseWriteOptions{});
  if (!res.success && error_out) {
    *error_out = res.error;
  }
  return res.success;
}

} // namespace MapEditor::IO
