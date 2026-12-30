#include "IO/Spawns/SplitCanarySpawnCodec.h"
#include "IO/Spawns/SpawnXmlWriteUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <format>
#include <pugixml.hpp>
#include <spdlog/spdlog.h>
#include <unordered_set>

namespace MapEditor::IO {
namespace {

using namespace SpawnDetail;

void appendSplitCreatureXml(pugi::xml_node &spawn_node, const char *tag,
                            const std::string &name, int32_t dx, int32_t dy,
                            int16_t z, int32_t spawn_time, int32_t direction,
                            std::optional<uint32_t> weight, bool emit_weight) {
  pugi::xml_node node = spawn_node.append_child(tag);
  node.append_attribute("name") = name.c_str();
  node.append_attribute("x") = dx;
  node.append_attribute("y") = dy;
  node.append_attribute("z") = static_cast<int>(z);
  node.append_attribute("spawntime") = spawn_time;
  node.append_attribute("direction") = direction;
  if (emit_weight && weight.has_value()) {
    node.append_attribute("weight") = *weight;
  }
}

} // namespace

std::string_view SplitCanarySpawnCodec::codecId() const noexcept {
  return Domain::SpawnCodecs::kCanarySplit;
}

std::string_view SplitCanarySpawnCodec::displayName() const noexcept {
  return "Canary Split (<monsters> / <npcs>)";
}

Domain::SpawnStorageMode SplitCanarySpawnCodec::storageMode() const noexcept {
  return Domain::SpawnStorageMode::SplitMonsterNpc;
}

bool SplitCanarySpawnCodec::canReadRootTag(
    std::string_view root_tag) const noexcept {
  return Utils::equalsIgnoreCaseAscii(root_tag, "monsters") ||
         Utils::equalsIgnoreCaseAscii(root_tag, "npcs");
}

ParsedSpawnFile SplitCanarySpawnCodec::parseFile(
    const std::filesystem::path &path, const SpawnReadOptions &options) const {
  ParsedSpawnFile out;
  if (options.is_cancelled && options.is_cancelled()) {
    out.error = "Spawn XML loading cancelled";
    return out;
  }
  pugi::xml_document doc;
  if (!loadXmlFileChecked(path, doc, out.error)) return out;

  pugi::xml_node root;
  for (const pugi::xml_node child : doc.children()) {
    if (child.type() == pugi::node_element && canReadRootTag(child.name())) {
      root = child;
      break;
    }
  }
  if (!root) {
    out.error = "Invalid root node: expected <monsters> or <npcs>";
    return out;
  }
  return parseRoot(root, path, options);
}

ParsedSpawnFile SplitCanarySpawnCodec::parseRoot(
    const pugi::xml_node &root, const std::filesystem::path &path,
    const SpawnReadOptions &options) const {
  ParsedSpawnFile out;
  if (!root || !canReadRootTag(root.name())) {
    out.error = "Invalid root node: expected <monsters> or <npcs>";
    return out;
  }

  const bool is_npcs_root = Utils::equalsIgnoreCaseAscii(root.name(), "npcs");
  const char *expected_tag = is_npcs_root ? "npc" : "monster";
  out.incoming_kind =
      (options.filter == SpawnKindFilter::NpcsOnly || is_npcs_root)
          ? Domain::SpawnKind::Npc
          : Domain::SpawnKind::Monster;
  out.npc_split_context =
      (options.filter == SpawnKindFilter::NpcsOnly || is_npcs_root);

  const std::string path_utf8 = Utils::fromUtf8Path(path);
  size_t node_iter = 0u;
  for (const pugi::xml_node spawn_node : root.children()) {
    if ((node_iter++ & 0x3Fu) == 0u && options.is_cancelled &&
        options.is_cancelled()) {
      out.error = "Spawn XML loading cancelled";
      return out;
    }
    if (spawn_node.type() != pugi::node_element) continue;
    const std::string_view child_tag = spawn_node.name();
    const bool matches_expected =
        Utils::equalsIgnoreCaseAscii(child_tag, expected_tag);
    const bool is_hybrid_spawn =
        !matches_expected && Utils::equalsIgnoreCaseAscii(child_tag, "spawn");
    if (!matches_expected && !is_hybrid_spawn) continue;
    if (is_hybrid_spawn) {
      spdlog::debug("SplitCanarySpawnCodec: Accepting hybrid <{}> inside <{}> in '{}'",
                    child_tag, root.name(), path_utf8);
    }

    const auto header = parseSpawnHeader(spawn_node, path_utf8, &out.warnings);
    if (!header) continue;

    ParsedSpawnEntry entry{header->pos, header->radius, out.incoming_kind, {}, {}, {}};
    for (const pugi::xml_node creature_node : spawn_node.children()) {
      if (creature_node.type() != pugi::node_element) continue;
      if (auto cr = parseCreatureEntry(creature_node, header->pos,
                                       options.filter, options.rules,
                                       &out.warnings)) {
        entry.creatures.push_back(std::move(*cr));
      }
    }
    out.spawns.push_back(std::move(entry));
  }
  if (options.is_cancelled && options.is_cancelled()) {
    out.error = "Spawn XML loading cancelled";
    return out;
  }
  out.success = true;
  return out;
}

SpawnReadResult SplitCanarySpawnCodec::read(
    const std::filesystem::path &path, Domain::ChunkedMap &map,
    const SpawnReadOptions &options) const {
  SpawnReadResult result;
  if (options.is_cancelled && options.is_cancelled()) {
    result.error = "Spawn XML loading cancelled";
    return result;
  }
  pugi::xml_document doc;
  if (!loadXmlFileChecked(path, doc, result.error)) return result;

  pugi::xml_node root;
  for (const pugi::xml_node child : doc.children()) {
    if (child.type() == pugi::node_element && canReadRootTag(child.name())) {
      root = child;
      break;
    }
  }
  if (!root) {
    result.error = "Invalid root node: expected <monsters> or <npcs>";
    return result;
  }
  return readRoot(root, path, map, options);
}

SpawnReadResult SplitCanarySpawnCodec::readRoot(
    const pugi::xml_node &root, const std::filesystem::path &path,
    Domain::ChunkedMap &map, const SpawnReadOptions &options) const {
  SpawnReadResult result;
  const ParsedSpawnFile parsed = parseRoot(root, path, options);
  result.warnings = parsed.warnings;
  if (!parsed.success) {
    result.error = parsed.error;
    return result;
  }

  size_t spawn_iter = 0u;
  for (const auto &spawn_entry : parsed.spawns) {
    if ((spawn_iter++ & 0x3Fu) == 0u && options.is_cancelled &&
        options.is_cancelled()) {
      result.error = "Spawn XML loading cancelled";
      return result;
    }
    Domain::Tile *center_tile =
        ensureSpawnOnMap(map, spawn_entry, result.spawns_loaded);
    if (!center_tile) continue;

    for (const auto &cr : spawn_entry.creatures) {
      applyParsedCreatureToMap(cr, map, *center_tile, spawn_entry.center,
                               parsed.npc_split_context,
                               options.rules.disallow_duplicate_monster_per_tile,
                               result.creatures_loaded, result.warnings);
    }
  }
  result.success = true;
  return result;
}

SpawnWriteResult SplitCanarySpawnCodec::write(
    const std::filesystem::path &path, const Domain::ChunkedMap &map,
    const SpawnWriteOptions &options) const {
  SpawnWriteResult result;
  if (options.is_cancelled && options.is_cancelled()) {
    result.error = "Cancelled";
    return result;
  }
  const SpawnKindFilter effective_filter =
      (options.filter == SpawnKindFilter::NpcsOnly)
          ? SpawnKindFilter::NpcsOnly
          : SpawnKindFilter::MonstersOnly;
  const bool is_npcs = (effective_filter == SpawnKindFilter::NpcsOnly);
  const char *root_tag = is_npcs ? "npcs" : "monsters";
  const char *spawn_tag = is_npcs ? "npc" : "monster";

  pugi::xml_document doc;
  pugi::xml_node root;
  if (!prepareWriteDocument(path, root_tag, doc, root, result.error)) {
    return result;
  }

  const auto spawn_map = collectSpawnsByPosition(map);
  const auto by_floor = collectCreaturesByFloor(map);
  const auto assigned =
      assignCreaturesToSpawns(spawn_map, by_floor, effective_filter, {});

  size_t spawn_iter = 0u;
  for (const auto &[pos, spawn] : spawn_map) {
    if ((spawn_iter++ & 0x3Fu) == 0u && options.is_cancelled &&
        options.is_cancelled()) {
      result.error = "Cancelled";
      return result;
    }
    if (!spawn) continue;
    const int32_t write_radius = effectiveSpawnRadius(*spawn, effective_filter);
    if (!isValidWriteRadius(write_radius)) continue;

    pugi::xml_node spawn_node = root.append_child(spawn_tag);
    spawn_node.append_attribute("centerx") = pos.x;
    spawn_node.append_attribute("centery") = pos.y;
    spawn_node.append_attribute("centerz") = static_cast<int>(pos.z);
    spawn_node.append_attribute("radius") = write_radius;

    if (const auto ait = assigned.find(pos); ait != assigned.end()) {
      for (const TileCreatureRef &ref : ait->second) {
        const Domain::Creature *cr = ref.creature;
        if (!cr || !ref.tile) continue;
        const Domain::Position cpos = ref.tile->getPosition();
        const int32_t dx = cpos.x - pos.x;
        const int32_t dy = cpos.y - pos.y;
        const int32_t st = clampWriteSpawnTime(
            cr->spawn_time, cr->name, cpos, options.rules, &result.warnings);

        if (cr->is_npc) {
          appendSplitCreatureXml(spawn_node, "npc", cr->name, dx, dy, cpos.z,
                                 st, cr->direction, std::nullopt, false);
          ++result.creatures_written;
          for (const auto &alt : cr->alternatives) {
            const int32_t alt_st = clampWriteSpawnTime(
                alt.spawn_time, alt.name, cpos, options.rules, &result.warnings);
            appendSplitCreatureXml(spawn_node, "npc", alt.name, dx, dy, cpos.z,
                                   alt_st, alt.direction, std::nullopt, false);
            ++result.creatures_written;
          }
          continue;
        }

        // Collect surviving monster variants for this tile so we can guard
        // against totalWeight == 0 underflow in CrystalServer.
        struct PendingMonster {
          std::string_view name;
          int32_t spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
          int32_t direction = 0;
          std::optional<uint32_t> weight;
        };
        std::vector<PendingMonster> variants;
        variants.reserve(1u + cr->alternatives.size());
        variants.push_back(PendingMonster{cr->name, st, cr->direction, cr->weight});

        if (!cr->alternatives.empty()) {
          std::unordered_set<std::string> seen_names;
          seen_names.insert(Utils::toLowerAscii(cr->name));
          for (const auto &alt : cr->alternatives) {
            const std::string lower = Utils::toLowerAscii(alt.name);
            if (options.rules.disallow_duplicate_monster_per_tile &&
                !seen_names.insert(lower).second) {
              pushWarning(
                  &result.warnings,
                  std::format("SplitCanarySpawnCodec: Skipping duplicate monster name '{}' on tile ({},{},{}) during split save",
                              alt.name, cpos.x, cpos.y, cpos.z));
              continue;
            }
            const int32_t alt_st = clampWriteSpawnTime(
                alt.spawn_time, alt.name, cpos, options.rules, &result.warnings);
            variants.push_back(
                PendingMonster{alt.name, alt_st, alt.direction, alt.weight});
          }
        }

        bool any_explicit = false;
        bool any_omitted = false;
        uint64_t total_explicit_weight = 0u;
        for (const auto &v : variants) {
          if (v.weight.has_value()) {
            any_explicit = true;
            total_explicit_weight += *v.weight;
          } else {
            any_omitted = true;
          }
        }
        if (any_explicit && !any_omitted && total_explicit_weight == 0u) {
          pushWarning(
              &result.warnings,
              std::format("SplitCanarySpawnCodec: Monster '{}' at ({},{},{}) has total explicit weight=0 (causes server underflow); clamping primary weight to 1",
                          variants.front().name, cpos.x, cpos.y, cpos.z));
          variants.front().weight = 1u;
        }

        for (const auto &v : variants) {
          appendSplitCreatureXml(spawn_node, "monster", std::string(v.name),
                                 dx, dy, cpos.z, v.spawn_time, v.direction,
                                 v.weight, true);
          ++result.creatures_written;
        }
      }
    }

    if (options.omit_empty_spawns && !spawn_node.first_child()) {
      root.remove_child(spawn_node);
      ++result.omitted_empty_spawns;
    } else {
      ++result.spawns_written;
    }
  }

  if (options.is_cancelled && options.is_cancelled()) {
    result.error = "Cancelled";
    return result;
  }
  if (!saveWriteDocument(doc, path, result.error)) return result;
  result.success = true;
  return result;
}

} // namespace MapEditor::IO
