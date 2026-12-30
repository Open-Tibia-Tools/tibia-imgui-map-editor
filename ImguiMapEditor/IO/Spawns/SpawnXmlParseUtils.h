#pragma once

#include "Core/Config.h"
#include "Domain/FormatRules.h"
#include "IO/Spawns/ISpawnCodec.h"
#include "IO/Spawns/SpawnXmlModelUtils.h"
#include "Utils/AsciiStringUtils.h"
#include <charconv>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::IO::SpawnDetail {

struct ParsedSpawnHeader {
  Domain::Position pos;
  int32_t radius = 1;
};

struct StringXmlWriter final : pugi::xml_writer {
  std::string output;
  void write(const void *data, size_t size) override {
    output.append(static_cast<const char *>(data), size);
  }
};

[[nodiscard]] inline std::string serializeXmlNode(const pugi::xml_node &node) {
  StringXmlWriter writer;
  node.print(writer, "", pugi::format_raw | pugi::format_no_declaration);
  return writer.output;
}

[[nodiscard]] inline bool fitsInt32(int64_t v) noexcept {
  return v >= std::numeric_limits<int32_t>::min() &&
         v <= std::numeric_limits<int32_t>::max();
}

[[nodiscard]] inline std::optional<int64_t>
parseInt64(std::string_view text) noexcept {
  text = Utils::trimAsciiWhitespace(text);
  if (text.empty()) return std::nullopt;
  if (text.front() == '+') {
    text.remove_prefix(1);
    if (text.empty() || text.front() == '-' || text.front() == '+') {
      return std::nullopt;
    }
  }
  int64_t value = 0;
  const auto [ptr, ec] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  return (ec == std::errc{} && ptr == text.data() + text.size())
             ? std::optional<int64_t>(value)
             : std::nullopt;
}

[[nodiscard]] inline std::optional<int64_t>
parseXmlInt64(const pugi::xml_attribute &attr) noexcept {
  return attr ? parseInt64(attr.value()) : std::nullopt;
}

[[nodiscard]] inline bool hasElementChild(const pugi::xml_node &node) noexcept {
  for (const pugi::xml_node child : node.children()) {
    if (child.type() == pugi::node_element) return true;
  }
  return false;
}

inline void pushWarning(std::vector<std::string> *warnings, std::string msg) {
  spdlog::warn("{}", msg);
  if (warnings) warnings->push_back(std::move(msg));
}

[[nodiscard]] inline int32_t computeMinimumCoveringRadius(
    const pugi::xml_node &spawn_node, const Domain::Position &center) noexcept {
  auto safeAbsOffset = [](int64_t v) noexcept -> int32_t {
    const int64_t mag = (v == std::numeric_limits<int64_t>::min())
                            ? std::numeric_limits<int64_t>::max()
                            : (v < 0 ? -v : v);
    return static_cast<int32_t>(
        std::min<int64_t>(mag, Config::Map::MAX_SIZE));
  };
  int32_t max_offset = Config::Spawn::MIN_RADIUS;
  for (const pugi::xml_node child : spawn_node.children()) {
    if (child.type() != pugi::node_element) {
      continue;
    }
    const auto ox = parseXmlInt64(child.attribute("x"));
    const auto oy = parseXmlInt64(child.attribute("y"));
    if (!ox || !oy || !fitsInt32(*ox) || !fitsInt32(*oy)) {
      continue;
    }
    const int64_t wx = static_cast<int64_t>(center.x) + *ox;
    const int64_t wy = static_cast<int64_t>(center.y) + *oy;
    if (wx <= 0 || wy <= 0 || wx > Config::Map::MAX_SIZE ||
        wy > Config::Map::MAX_SIZE) {
      continue;
    }
    max_offset = std::max<int32_t>(
        max_offset, std::max(safeAbsOffset(*ox), safeAbsOffset(*oy)));
  }
  return std::max<int32_t>(Config::Spawn::MIN_RADIUS, max_offset);
}

[[nodiscard]] inline std::optional<ParsedSpawnHeader>
parseSpawnHeader(const pugi::xml_node &spawn_node, std::string_view path_utf8,
                 std::vector<std::string> *warnings) {
  const auto cx = parseXmlInt64(spawn_node.attribute("centerx"));
  const auto cy = parseXmlInt64(spawn_node.attribute("centery"));
  const auto cz = parseXmlInt64(spawn_node.attribute("centerz"));
  if (!cx || !cy || !cz || !fitsInt32(*cx) || !fitsInt32(*cy) || *cx <= 0 ||
      *cy <= 0 || *cz < 0 || *cz > 15) {
    pushWarning(warnings,
                std::format("SpawnXmlReader: Invalid spawn center ('{}','{}','{}') in '{}', skipping",
                            spawn_node.attribute("centerx").value(),
                            spawn_node.attribute("centery").value(),
                            spawn_node.attribute("centerz").value(), path_utf8));
    return std::nullopt;
  }

  const Domain::Position center(static_cast<int32_t>(*cx),
                                static_cast<int32_t>(*cy),
                                static_cast<int16_t>(*cz));
  const auto radius_attr = spawn_node.attribute("radius");
  const bool has_children = hasElementChild(spawn_node);
  int32_t radius = Config::Spawn::MIN_RADIUS;
  if (!radius_attr) {
    if (!has_children) {
      pushWarning(warnings,
                  std::format("SpawnXmlReader: Missing radius on empty spawn at {},{},{} in '{}', skipping",
                              center.x, center.y, center.z, path_utf8));
      return std::nullopt;
    }
    radius = computeMinimumCoveringRadius(spawn_node, center);
    pushWarning(warnings,
                std::format("SpawnXmlReader: Missing radius at {},{},{} in '{}' - normalized to finite radius {}",
                            center.x, center.y, center.z, path_utf8, radius));
  } else {
    const auto parsed_r = parseXmlInt64(radius_attr);
    if (!parsed_r || !fitsInt32(*parsed_r) || *parsed_r < -1) {
      pushWarning(warnings,
                  std::format("SpawnXmlReader: Invalid radius ('{}') at {},{},{} in '{}', skipping",
                              radius_attr.value(), center.x, center.y, center.z, path_utf8));
      return std::nullopt;
    }
    if (*parsed_r <= 0) {
      if (!has_children) {
        pushWarning(warnings,
                    std::format("SpawnXmlReader: Non-positive radius ({}) on empty spawn at {},{},{} in '{}', skipping",
                                *parsed_r, center.x, center.y, center.z, path_utf8));
        return std::nullopt;
      }
      radius = computeMinimumCoveringRadius(spawn_node, center);
      pushWarning(warnings,
                  std::format("SpawnXmlReader: Normalizing non-positive radius ({}) to finite radius {} at {},{},{} in '{}'",
                              *parsed_r, radius, center.x, center.y, center.z, path_utf8));
    } else {
      if (*parsed_r > Config::Spawn::MAX_RADIUS) {
        pushWarning(warnings,
                    std::format("SpawnXmlReader: Spawn radius ({}) exceeds {} at {},{},{} in '{}'; preserving exact radius",
                                *parsed_r, Config::Spawn::MAX_RADIUS, center.x, center.y, center.z, path_utf8));
      }
      radius = static_cast<int32_t>(*parsed_r);
    }
  }
  return ParsedSpawnHeader{center, radius};
}

[[nodiscard]] inline int32_t parseCreatureSpawnTime(
    const pugi::xml_node &node, std::string_view name,
    const Domain::Position &spawn_pos, const Domain::EffectiveFormatRules &rules,
    std::vector<std::string> *warnings) {
  const int32_t min_time = std::max<int32_t>(Config::Spawn::MIN_SPAWN_TIME,
                                             rules.min_spawn_time_sec);
  if (const auto attr = node.attribute("spawntime")) {
    if (const auto st = parseXmlInt64(attr); st && *st >= 1 && fitsInt32(*st)) {
      const auto value = static_cast<int32_t>(*st);
      if (value < min_time) {
        pushWarning(warnings,
                    std::format("SpawnXmlReader: Creature '{}' spawntime {}s is below {} minimum ({}s) at {},{},{}",
                                name, value, Domain::serverFamilyDisplayName(rules.server_family),
                                min_time, spawn_pos.x, spawn_pos.y, spawn_pos.z));
      }
      return value;
    }
    pushWarning(warnings,
                std::format("SpawnXmlReader: Creature '{}' invalid spawntime ('{}') at {},{},{} - defaulting to {}",
                            name, attr.value(), spawn_pos.x, spawn_pos.y, spawn_pos.z,
                            Config::Spawn::DEFAULT_SPAWN_TIME));
  } else {
    pushWarning(warnings,
                std::format("SpawnXmlReader: Creature '{}' missing spawntime at {},{},{} - defaulting to {}",
                            name, spawn_pos.x, spawn_pos.y, spawn_pos.z,
                            Config::Spawn::DEFAULT_SPAWN_TIME));
  }
  return Config::Spawn::DEFAULT_SPAWN_TIME;
}

[[nodiscard]] inline int32_t parseCreatureDirection(
    const pugi::xml_node &node, std::string_view name,
    const Domain::Position &spawn_pos, const Domain::EffectiveFormatRules &rules,
    std::vector<std::string> *warnings, bool is_npc = false) {
  // TFS NPCs default to South (2) when direction is omitted in XML.
  const int32_t def_dir =
      (is_npc && rules.server_family == Domain::ServerFamily::Tfs)
          ? 2
          : static_cast<int32_t>(rules.default_spawn_direction);
  if (const auto attr = node.attribute("direction")) {
    if (const auto dir = parseXmlInt64(attr); dir && *dir >= 0 && *dir <= 3) {
      return static_cast<int32_t>(*dir);
    }
    pushWarning(warnings,
                std::format("SpawnXmlReader: Creature '{}' invalid direction ('{}') at {},{},{} - defaulting to {}",
                            name, attr.value(), spawn_pos.x, spawn_pos.y, spawn_pos.z, def_dir));
  }
  return def_dir;
}

[[nodiscard]] inline std::optional<uint32_t>
parseCreatureWeight(const pugi::xml_node &node, std::string_view name,
                    const Domain::Position &pos,
                    std::vector<std::string> *warnings) {
  if (const auto attr = node.attribute("weight")) {
    if (const auto w = parseXmlInt64(attr);
        w && *w >= 0 &&
        *w <= static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
      return static_cast<uint32_t>(*w);
    }
    pushWarning(warnings,
                std::format("SpawnXmlReader: Creature '{}' invalid weight ('{}') at {},{},{} - omitting weight",
                            name, attr.value(), pos.x, pos.y, pos.z));
  }
  return std::nullopt;
}

[[nodiscard]] inline std::optional<ParsedCreatureEntry>
parseCreatureEntry(const pugi::xml_node &node, const Domain::Position &spawn_pos,
                   SpawnKindFilter filter,
                   const Domain::EffectiveFormatRules &rules,
                   std::vector<std::string> *warnings) {
  const std::string_view tag = node.name();
  const bool is_monster = Utils::equalsIgnoreCaseAscii(tag, "monster");
  const bool is_npc = Utils::equalsIgnoreCaseAscii(tag, "npc");
  if (!is_monster && !is_npc) return std::nullopt;
  if ((filter == SpawnKindFilter::MonstersOnly && is_npc) ||
      (filter == SpawnKindFilter::NpcsOnly && !is_npc)) {
    const std::string_view skipped_name = node.attribute("name").value();
    pushWarning(
        warnings,
        std::format("SpawnXmlReader: Skipping <{}> '{}' at {},{},{} because "
                    "active filter expects {}",
                    tag, skipped_name.empty() ? "<unnamed>" : skipped_name,
                    spawn_pos.x, spawn_pos.y, spawn_pos.z,
                    (filter == SpawnKindFilter::MonstersOnly) ? "monsters only"
                                                              : "NPCs only"));
    return std::nullopt;
  }

  std::string name = node.attribute("name").as_string();
  if (name.empty()) {
    pushWarning(warnings, std::format("SpawnXmlReader: Creature missing name at {},{},{}",
                                      spawn_pos.x, spawn_pos.y, spawn_pos.z));
    return std::nullopt;
  }
  const auto ox = parseXmlInt64(node.attribute("x"));
  const auto oy = parseXmlInt64(node.attribute("y"));
  if (!ox || !oy) {
    pushWarning(warnings, std::format("SpawnXmlReader: Creature '{}' missing/malformed x/y at {},{},{}",
                                      name, spawn_pos.x, spawn_pos.y, spawn_pos.z));
    return std::nullopt;
  }
  if (const auto z_attr = node.attribute("z")) {
    const auto parsed_z = parseXmlInt64(z_attr);
    if (!parsed_z) {
      pushWarning(warnings, std::format("SpawnXmlReader: Creature '{}' malformed z ('{}') at {},{},{}",
                                        name, z_attr.value(), spawn_pos.x, spawn_pos.y, spawn_pos.z));
      return std::nullopt;
    }
    if (*parsed_z != spawn_pos.z) {
      pushWarning(warnings, std::format("SpawnXmlReader: Creature '{}' z={} differs from centerz={}; forcing onto floor {}",
                                        name, *parsed_z, spawn_pos.z, spawn_pos.z));
    }
  }
  const int64_t cx = static_cast<int64_t>(spawn_pos.x) + *ox;
  const int64_t cy = static_cast<int64_t>(spawn_pos.y) + *oy;
  if (!fitsInt32(cx) || !fitsInt32(cy) || cx <= 0 || cy <= 0) {
    pushWarning(warnings, std::format("SpawnXmlReader: Creature '{}' invalid position ({},{},{})",
                                      name, cx, cy, spawn_pos.z));
    return std::nullopt;
  }
  const Domain::Position pos(static_cast<int32_t>(cx), static_cast<int32_t>(cy),
                             spawn_pos.z);
  const int32_t spawn_time =
      parseCreatureSpawnTime(node, name, spawn_pos, rules, warnings);
  const int32_t direction =
      parseCreatureDirection(node, name, spawn_pos, rules, warnings, is_npc);
  const std::optional<uint32_t> weight =
      parseCreatureWeight(node, name, pos, warnings);
  return ParsedCreatureEntry{
      .name = std::move(name),
      .pos = pos,
      .spawn_time = spawn_time,
      .direction = direction,
      .weight = weight,
      .is_npc = is_npc,
  };
}

} // namespace MapEditor::IO::SpawnDetail
