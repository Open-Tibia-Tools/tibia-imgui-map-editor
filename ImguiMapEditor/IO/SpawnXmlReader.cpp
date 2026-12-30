#include "SpawnXmlReader.h"
#include "Domain/FormatRules.h"
#include "IO/Spawns/SpawnCodecRegistry.h"
#include "IO/Spawns/SpawnXmlWriteUtils.h"
#include <pugixml.hpp>
#include <string>
#include <string_view>

namespace MapEditor {
namespace IO {
namespace {

[[nodiscard]] pugi::xml_node loadSpawnRootNode(const std::filesystem::path &path,
                                               pugi::xml_document &doc,
                                               std::string &error) {
  if (!SpawnDetail::loadXmlFileChecked(path, doc, error)) {
    return {};
  }
  for (const pugi::xml_node child : doc.children()) {
    if (child.type() == pugi::node_element) {
      return child;
    }
  }
  error = "Invalid root node: expected <spawns>, <monsters>, <npcs>";
  return {};
}

[[nodiscard]] Domain::EffectiveFormatRules
resolveMapSpawnRules(const Domain::ChunkedMap &map) noexcept {
  return Domain::resolveFormatRules(map.getFormatProfile(), nullptr,
                                    map.getVersion().items_major_version,
                                    map.getVersion().items_minor_version);
}

} // namespace

Domain::Spawn SpawnXmlReader::makeSpawn(const Domain::Position &pos,
                                        int32_t radius,
                                        Domain::SpawnKind kind) noexcept {
  return SpawnDetail::makeSpawnData(pos, radius, kind);
}

bool SpawnXmlReader::mergeSpawnData(Domain::Spawn &existing,
                                    const Domain::Spawn &incoming) noexcept {
  return SpawnDetail::mergeSpawnData(existing, incoming);
}

bool SpawnXmlReader::expandSpawnRadiusForCreature(
    Domain::Spawn &activeSpawn, const Domain::Position &spawnPos,
    const Domain::Position &creaturePos, bool isNpc,
    bool npcSplitContext) noexcept {
  return SpawnDetail::expandSpawnRadiusForCreature(
      activeSpawn, spawnPos, creaturePos, isNpc, npcSplitContext);
}

bool SpawnXmlReader::appendUniqueCreatureAlternative(
    Domain::Creature &target, const Domain::CreatureAlternative &candidate) {
  return SpawnDetail::appendUniqueCreatureAlternative(target, candidate);
}

ParsedSpawnFile SpawnXmlReader::parseFile(const std::filesystem::path &path,
                                          SpawnKindFilter filter) {
  SpawnReadOptions options;
  options.filter = filter;
  if (filter != SpawnKindFilter::All) {
    Domain::MapFormatProfile split_profile;
    split_profile.server_family = Domain::ServerFamily::Canary;
    split_profile.spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
    options.rules = Domain::resolveFormatRules(split_profile);
  }
  return parseFile(path, options);
}

ParsedSpawnFile SpawnXmlReader::parseFile(const std::filesystem::path &path,
                                          const SpawnReadOptions &options) {
  ParsedSpawnFile out;
  if (options.is_cancelled && options.is_cancelled()) {
    out.error = "Spawn XML loading cancelled";
    return out;
  }
  pugi::xml_document doc;
  const pugi::xml_node root = loadSpawnRootNode(path, doc, out.error);
  if (!root) {
    return out;
  }
  if (options.is_cancelled && options.is_cancelled()) {
    out.error = "Spawn XML loading cancelled";
    return out;
  }
  const auto registry = SpawnCodecRegistry::createDefault();
  const ISpawnCodec *codec = registry.findForRootTag(root.name());
  if (!codec) {
    out.error = "Invalid root node: expected <spawns>, <monsters>, <npcs>";
    return out;
  }
  return codec->parseRoot(root, path, options);
}

SpawnXmlReader::Result SpawnXmlReader::read(const std::filesystem::path &path,
                                            Domain::ChunkedMap &map,
                                            SpawnKindFilter filter) {
  SpawnReadOptions options;
  options.filter = filter;
  options.rules = resolveMapSpawnRules(map);
  return read(path, map, options);
}

SpawnXmlReader::Result SpawnXmlReader::read(const std::filesystem::path &path,
                                            Domain::ChunkedMap &map,
                                            const SpawnReadOptions &options) {
  return read(path, map, options, {});
}

SpawnXmlReader::Result
SpawnXmlReader::read(const std::filesystem::path &path, Domain::ChunkedMap &map,
                     const SpawnReadOptions &options,
                     const std::function<bool()> &is_cancelled) {
  Result result;
  SpawnReadOptions effective_options = options;
  if (is_cancelled) {
    if (effective_options.is_cancelled) {
      auto prev = std::move(effective_options.is_cancelled);
      effective_options.is_cancelled = [prev = std::move(prev), is_cancelled]() {
        return prev() || is_cancelled();
      };
    } else {
      effective_options.is_cancelled = is_cancelled;
    }
  }
  auto cancelled = [&]() {
    return effective_options.is_cancelled && effective_options.is_cancelled();
  };
  if (cancelled()) {
    result.error = "Spawn XML loading cancelled";
    return result;
  }
  pugi::xml_document doc;
  const pugi::xml_node root = loadSpawnRootNode(path, doc, result.error);
  if (!root) {
    return result;
  }
  if (cancelled()) {
    result.error = "Spawn XML loading cancelled";
    return result;
  }
  const auto registry = SpawnCodecRegistry::createDefault();
  const ISpawnCodec *codec = registry.findForRootTag(root.name());
  if (!codec) {
    result.error = "Invalid root node: expected <spawns>, <monsters>, <npcs>";
    return result;
  }
  const SpawnReadResult codec_res =
      codec->readRoot(root, path, map, effective_options);
  result.success = codec_res.success;
  result.error = codec_res.error;
  result.warnings = codec_res.warnings;
  result.spawns_loaded = codec_res.spawns_loaded;
  result.creatures_loaded = codec_res.creatures_loaded;
  result.monster_groups_loaded = codec_res.monster_groups_loaded;
  result.opaque_nodes_preserved = codec_res.opaque_nodes_preserved;
  return result;
}

} // namespace IO
} // namespace MapEditor
