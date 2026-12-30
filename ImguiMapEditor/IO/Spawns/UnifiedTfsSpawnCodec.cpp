#include "IO/Spawns/UnifiedTfsSpawnCodec.h"
#include "IO/Spawns/SpawnXmlWriteUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <format>
#include <map>
#include <pugixml.hpp>
#include <set>

namespace MapEditor::IO {
namespace {

using namespace SpawnDetail;

[[nodiscard]] std::optional<Domain::TfsMonsterGroup>
parseTfsMonsterGroup(const pugi::xml_node &group_node,
                     const Domain::Position &spawn_pos,
                     const Domain::EffectiveFormatRules &rules,
                     std::vector<std::string> *warnings) {
  const auto ox = parseXmlInt64(group_node.attribute("x"));
  const auto oy = parseXmlInt64(group_node.attribute("y"));
  if (!ox || !oy) {
    pushWarning(warnings, std::format("UnifiedTfsSpawnCodec: <monsters> missing x/y at {},{},{}",
                                      spawn_pos.x, spawn_pos.y, spawn_pos.z));
    return std::nullopt;
  }
  if (const auto z_attr = group_node.attribute("z")) {
    const auto parsed_z = parseXmlInt64(z_attr);
    if (!parsed_z) {
      pushWarning(warnings, std::format("UnifiedTfsSpawnCodec: <monsters> malformed z ('{}') at {},{},{}",
                                        z_attr.value(), spawn_pos.x, spawn_pos.y, spawn_pos.z));
      return std::nullopt;
    }
    if (*parsed_z != spawn_pos.z) {
      pushWarning(warnings, std::format("UnifiedTfsSpawnCodec: <monsters> z={} != centerz={}; forcing floor {}",
                                        *parsed_z, spawn_pos.z, spawn_pos.z));
    }
  }
  const int64_t tx = static_cast<int64_t>(spawn_pos.x) + *ox;
  const int64_t ty = static_cast<int64_t>(spawn_pos.y) + *oy;
  if (!fitsInt32(tx) || !fitsInt32(ty) || tx <= 0 || ty <= 0) {
    pushWarning(warnings, std::format("UnifiedTfsSpawnCodec: <monsters> invalid pos ({},{},{})",
                                      tx, ty, spawn_pos.z));
    return std::nullopt;
  }

  Domain::TfsMonsterGroup group;
  group.spawn_center = spawn_pos;
  group.tile_pos = Domain::Position(static_cast<int32_t>(tx),
                                    static_cast<int32_t>(ty), spawn_pos.z);
  group.spawn_time =
      parseCreatureSpawnTime(group_node, "<monsters>", spawn_pos, rules, warnings);
  if (const auto dir_attr = group_node.attribute("direction")) {
    if (const auto d = parseXmlInt64(dir_attr); d && *d >= 0 && *d <= 3) {
      group.direction = static_cast<int32_t>(*d);
    }
  }
  for (const pugi::xml_node child : group_node.children()) {
    if (child.type() != pugi::node_element ||
        !Utils::equalsIgnoreCaseAscii(child.name(), "monster")) {
      continue;
    }
    std::string mname = child.attribute("name").as_string();
    if (mname.empty()) continue;
    std::optional<uint16_t> chance;
    if (const auto ch_attr = child.attribute("chance")) {
      if (const auto ch = parseXmlInt64(ch_attr); ch && *ch >= 0 && *ch <= 0xFFFF) {
        chance = static_cast<uint16_t>(*ch);
      } else {
        pushWarning(warnings, std::format("UnifiedTfsSpawnCodec: Invalid chance '{}' on '{}' at {},{},{}",
                                          ch_attr.value(), mname, group.tile_pos.x,
                                          group.tile_pos.y, group.tile_pos.z));
      }
    }
    group.monsters.push_back(Domain::TfsMonsterChanceEntry{std::move(mname), chance});
  }
  if (group.monsters.empty()) {
    pushWarning(warnings, std::format("UnifiedTfsSpawnCodec: Empty <monsters> set at {},{},{}",
                                      group.tile_pos.x, group.tile_pos.y, group.tile_pos.z));
    return std::nullopt;
  }
  return group;
}

void writeTfsMonsterGroupXml(pugi::xml_node &spawn_node,
                             const Domain::Position &spawn_center,
                             const Domain::TfsMonsterGroup &group,
                             const Domain::ChunkedMap &map,
                             const Domain::EffectiveFormatRules &rules,
                             std::vector<std::string> &warnings) {
  const Domain::Tile *tile = map.getTile(group.tile_pos);
  const int32_t raw_st = (group.bound_to_tile && tile && tile->hasMonster())
                             ? tile->getMonster()->spawn_time
                             : group.spawn_time;
  const int32_t st = clampWriteSpawnTime(raw_st, "<monsters>", group.tile_pos,
                                         rules, &warnings);
  pugi::xml_node grp_node = spawn_node.append_child("monsters");
  grp_node.append_attribute("x") = group.tile_pos.x - spawn_center.x;
  grp_node.append_attribute("y") = group.tile_pos.y - spawn_center.y;
  grp_node.append_attribute("spawntime") = st;
  if (group.direction.has_value()) {
    grp_node.append_attribute("direction") = *group.direction;
  }
  for (const auto &m : group.monsters) {
    pugi::xml_node mn = grp_node.append_child("monster");
    mn.append_attribute("name") = m.name.c_str();
    if (m.chance.has_value()) {
      mn.append_attribute("chance") = static_cast<unsigned int>(*m.chance);
    }
  }
}

} // namespace

std::string_view UnifiedTfsSpawnCodec::codecId() const noexcept { return Domain::SpawnCodecs::kTfsUnified; }
std::string_view UnifiedTfsSpawnCodec::displayName() const noexcept { return "TFS Unified (<spawns>)"; }
Domain::SpawnStorageMode UnifiedTfsSpawnCodec::storageMode() const noexcept { return Domain::SpawnStorageMode::Unified; }
bool UnifiedTfsSpawnCodec::canReadRootTag(std::string_view root_tag) const noexcept {
  return Utils::equalsIgnoreCaseAscii(root_tag, "spawns");
}

ParsedSpawnFile UnifiedTfsSpawnCodec::parseFile(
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
    out.error = "Invalid root node: expected <spawns>";
    return out;
  }
  return parseRoot(root, path, options);
}

ParsedSpawnFile UnifiedTfsSpawnCodec::parseRoot(
    const pugi::xml_node &root, const std::filesystem::path &path,
    const SpawnReadOptions &options) const {
  ParsedSpawnFile out;
  if (!root || !canReadRootTag(root.name())) {
    out.error = "Invalid root node: expected <spawns>";
    return out;
  }

  out.incoming_kind =
      (options.filter == SpawnKindFilter::MonstersOnly)
          ? Domain::SpawnKind::Monster
          : ((options.filter == SpawnKindFilter::NpcsOnly)
                 ? Domain::SpawnKind::Npc
                 : (Domain::SpawnKind::Monster | Domain::SpawnKind::Npc));
  out.npc_split_context = (options.filter == SpawnKindFilter::NpcsOnly);

  const std::string path_utf8 = Utils::fromUtf8Path(path);
  size_t node_iter = 0u;
  for (const pugi::xml_node node : root.children()) {
    if ((node_iter++ & 0x3Fu) == 0u && options.is_cancelled &&
        options.is_cancelled()) {
      out.error = "Spawn XML loading cancelled";
      return out;
    }
    if (node.type() != pugi::node_element) continue;
    if (!Utils::equalsIgnoreCaseAscii(node.name(), "spawn")) {
      out.opaque_root_nodes.push_back(serializeXmlNode(node));
      pushWarning(&out.warnings,
                  std::format("UnifiedTfsSpawnCodec: Preserving unknown <{}> under <spawns> in '{}'",
                              node.name(), path_utf8));
      continue;
    }
    const auto header = parseSpawnHeader(node, path_utf8, &out.warnings);
    if (!header) continue;

    ParsedSpawnEntry entry{header->pos, header->radius, out.incoming_kind, {}, {}, {}};
    for (const pugi::xml_node child : node.children()) {
      if (child.type() != pugi::node_element) continue;
      const std::string_view tag = child.name();
      if (Utils::equalsIgnoreCaseAscii(tag, "monsters")) {
        if (options.filter == SpawnKindFilter::NpcsOnly) {
          pushWarning(&out.warnings,
                      std::format("UnifiedTfsSpawnCodec: Skipping <monsters> group at {},{},{} because active filter expects NPCs only",
                                  header->pos.x, header->pos.y, header->pos.z));
          continue;
        }
        if (auto grp = parseTfsMonsterGroup(child, header->pos, options.rules, &out.warnings)) {
          entry.monster_groups.push_back(std::move(*grp));
        }
      } else if (Utils::equalsIgnoreCaseAscii(tag, "monster") ||
                 Utils::equalsIgnoreCaseAscii(tag, "npc")) {
        if (auto cr = parseCreatureEntry(child, header->pos, options.filter,
                                         options.rules, &out.warnings)) {
          entry.creatures.push_back(std::move(*cr));
        }
      } else {
        entry.opaque_children.push_back(serializeXmlNode(child));
        pushWarning(&out.warnings,
                    std::format("UnifiedTfsSpawnCodec: Preserving unknown <{}> under <spawn> at {},{},{}",
                                tag, header->pos.x, header->pos.y, header->pos.z));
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

SpawnReadResult UnifiedTfsSpawnCodec::read(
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
    result.error = "Invalid root node: expected <spawns>";
    return result;
  }
  return readRoot(root, path, map, options);
}

SpawnReadResult UnifiedTfsSpawnCodec::readRoot(
    const pugi::xml_node &root, const std::filesystem::path &path,
    Domain::ChunkedMap &map, const SpawnReadOptions &options) const {
  SpawnReadResult result;
  const ParsedSpawnFile parsed = parseRoot(root, path, options);
  result.warnings = parsed.warnings;
  if (!parsed.success) {
    result.error = parsed.error;
    return result;
  }

  auto &opaque = map.mutableOpaqueSpawnXml();
  for (const auto &raw_root : parsed.opaque_root_nodes) {
    opaque.opaque_root_nodes.push_back(raw_root);
    ++result.opaque_nodes_preserved;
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

    for (const auto &raw_child : spawn_entry.opaque_children) {
      opaque.opaque_spawn_children.push_back(
          Domain::OpaqueSpawnChildXml{spawn_entry.center, raw_child});
      ++result.opaque_nodes_preserved;
    }

    for (const auto &group : spawn_entry.monster_groups) {
      Domain::TfsMonsterGroup stored = group;
      if (auto *active = center_tile->getSpawn();
          active && expandSpawnRadiusForCreature(*active, spawn_entry.center,
                                                 group.tile_pos, false, false)) {
        invalidateSpawnTile(*center_tile);
      }
      Domain::Tile *tile = (group.tile_pos == spawn_entry.center)
                               ? center_tile
                               : map.getTile(group.tile_pos);
      if (tile && !tile->hasMonster() && !group.monsters.empty()) {
        const int32_t dir = group.direction.value_or(
            static_cast<int32_t>(options.rules.default_spawn_direction));
        auto primary = std::make_unique<Domain::Creature>(
            group.monsters.front().name, group.spawn_time, dir, false);
        primary->setPosition(group.tile_pos);
        tile->setMonster(std::move(primary));
        stored.bound_to_tile = true;
        ++result.creatures_loaded;
      } else if (!tile) {
        pushWarning(&result.warnings,
                    std::format("UnifiedTfsSpawnCodec: <monsters> group references missing tile at {},{},{} (preserved unbound)",
                                group.tile_pos.x, group.tile_pos.y,
                                group.tile_pos.z));
      } else if (tile->hasMonster()) {
        pushWarning(&result.warnings,
                    std::format("UnifiedTfsSpawnCodec: <monsters> group at {},{},{} overlaps existing monster (preserved unbound)",
                                group.tile_pos.x, group.tile_pos.y,
                                group.tile_pos.z));
      }
      opaque.tfs_monster_groups.push_back(std::move(stored));
      ++result.monster_groups_loaded;
    }

    for (const auto &cr : spawn_entry.creatures) {
      applyParsedCreatureToMap(cr, map, *center_tile, spawn_entry.center, false,
                               false, result.creatures_loaded, result.warnings);
    }
  }
  result.success = true;
  return result;
}

SpawnWriteResult UnifiedTfsSpawnCodec::write(
    const std::filesystem::path &path, const Domain::ChunkedMap &map,
    const SpawnWriteOptions &options) const {
  SpawnWriteResult result;
  if (options.is_cancelled && options.is_cancelled()) {
    result.error = "Cancelled";
    return result;
  }
  pugi::xml_document doc;
  pugi::xml_node root;
  if (!prepareWriteDocument(path, "spawns", doc, root, result.error)) {
    return result;
  }

  const auto spawn_map = collectSpawnsByPosition(map);
  const auto &opaque = map.getOpaqueSpawnXml();

  std::map<Domain::Position, std::vector<const Domain::TfsMonsterGroup *>>
      groups_by_center;
  std::set<Domain::Position> pre_claimed;
  for (const auto &group : opaque.tfs_monster_groups) {
    const Domain::Tile *tile = map.getTile(group.tile_pos);
    if (group.bound_to_tile && (!tile || !tile->hasMonster())) continue;
    Domain::Position target_center = group.spawn_center;
    if (!spawn_map.contains(target_center)) {
      // Spawn center moved; relocate <monsters> group to a covering spawn.
      bool relocated = false;
      for (const auto &[spos, sp] : spawn_map) {
        if (!sp || spos.z != group.tile_pos.z) continue;
        const int32_t r = effectiveSpawnRadius(*sp, SpawnKindFilter::All);
        if (isValidWriteRadius(r) &&
            Domain::Spawn::isWithinRadius(r, group.tile_pos.x - spos.x,
                                          group.tile_pos.y - spos.y)) {
          target_center = spos;
          relocated = true;
          break;
        }
      }
      if (!relocated) continue;
    }
    groups_by_center[target_center].push_back(&group);
    pre_claimed.insert(group.tile_pos);
  }
  std::map<Domain::Position, std::vector<std::string_view>> opaque_by_center;
  for (const auto &child : opaque.opaque_spawn_children) {
    opaque_by_center[child.spawn_center].push_back(child.raw_xml);
  }

  const auto by_floor = collectCreaturesByFloor(map);
  const auto assigned = assignCreaturesToSpawns(spawn_map, by_floor,
                                                SpawnKindFilter::All, pre_claimed);

  size_t spawn_iter = 0u;
  for (const auto &[pos, spawn] : spawn_map) {
    if ((spawn_iter++ & 0x3Fu) == 0u && options.is_cancelled &&
        options.is_cancelled()) {
      result.error = "Cancelled";
      return result;
    }
    if (!spawn) continue;
    const int32_t write_radius =
        effectiveSpawnRadius(*spawn, SpawnKindFilter::All);
    if (!isValidWriteRadius(write_radius)) continue;

    pugi::xml_node spawn_node = root.append_child("spawn");
    spawn_node.append_attribute("centerx") = pos.x;
    spawn_node.append_attribute("centery") = pos.y;
    spawn_node.append_attribute("centerz") = static_cast<int>(pos.z);
    spawn_node.append_attribute("radius") = write_radius;

    if (const auto git = groups_by_center.find(pos); git != groups_by_center.end()) {
      for (const Domain::TfsMonsterGroup *group : git->second) {
        writeTfsMonsterGroupXml(spawn_node, pos, *group, map, options.rules,
                                result.warnings);
        ++result.creatures_written;
      }
    }
    if (const auto ait = assigned.find(pos); ait != assigned.end()) {
      for (const TileCreatureRef &ref : ait->second) {
        const Domain::Creature *cr = ref.creature;
        if (!cr || !ref.tile) continue;
        const Domain::Position cpos = ref.tile->getPosition();
        const char *tag = cr->is_npc ? "npc" : "monster";
        const int32_t st = clampWriteSpawnTime(
            cr->spawn_time, cr->name, cpos, options.rules, &result.warnings);
        pugi::xml_node node = spawn_node.append_child(tag);
        node.append_attribute("name") = cr->name.c_str();
        node.append_attribute("x") = cpos.x - pos.x;
        node.append_attribute("y") = cpos.y - pos.y;
        node.append_attribute("z") = static_cast<int>(cpos.z);
        node.append_attribute("spawntime") = st;
        node.append_attribute("direction") = cr->direction;
        ++result.creatures_written;
        for (const auto &alt : cr->alternatives) {
          const int32_t alt_st = clampWriteSpawnTime(
              alt.spawn_time, alt.name, cpos, options.rules, &result.warnings);
          pugi::xml_node alt_node = spawn_node.append_child(tag);
          alt_node.append_attribute("name") = alt.name.c_str();
          alt_node.append_attribute("x") = cpos.x - pos.x;
          alt_node.append_attribute("y") = cpos.y - pos.y;
          alt_node.append_attribute("z") = static_cast<int>(cpos.z);
          alt_node.append_attribute("spawntime") = alt_st;
          alt_node.append_attribute("direction") = alt.direction;
          ++result.creatures_written;
        }
      }
    }
    if (const auto oit = opaque_by_center.find(pos); oit != opaque_by_center.end()) {
      for (std::string_view raw_xml : oit->second) appendRawXmlFragment(spawn_node, raw_xml);
    }
    if (options.omit_empty_spawns && !spawn_node.first_child()) {
      root.remove_child(spawn_node);
      ++result.omitted_empty_spawns;
    } else {
      ++result.spawns_written;
    }
  }
  for (const auto &raw_root : opaque.opaque_root_nodes) {
    appendRawXmlFragment(root, raw_root);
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
