#include "Services/ClientDataService.h"

#include "IO/CreatureXmlReader.h"
#include "Utils/AsciiStringUtils.h"
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>

namespace MapEditor::Services {
namespace {

bool hasCreatureAppearance(const Domain::CreatureType *type) noexcept {
  return type && (type->outfit.lookType != 0 || type->outfit.lookItem != 0);
}

} // namespace

bool ClientDataService::loadCreatureData(
    const std::filesystem::path &creatures_xml_path,
    std::vector<const Domain::CreatureType *> *out_loaded) {
  auto result = IO::CreatureXmlReader::read(creatures_xml_path);
  if (!result.success) {
    spdlog::error("Failed to load creatures.xml: {}", result.error);
    return false;
  }
  if (out_loaded) {
    out_loaded->clear();
    out_loaded->reserve(result.creatures.size());
  }
  for (auto &creature : result.creatures) {
    if (!creature) {
      continue;
    }
    const std::string key = Utils::toLowerAscii(creature->name);
    auto &primary_map = creature->is_npc ? npc_map_ : monster_map_;
    Domain::CreatureType *stored = nullptr;
    if (auto it = primary_map.find(key); it != primary_map.end() && it->second) {
      *it->second = *creature;
      stored = it->second;
    } else {
      stored = creature.get();
      primary_map[key] = stored;
      creatures_.push_back(std::move(creature));
    }
    if (!stored->is_npc || !creature_map_.contains(key)) {
      creature_map_[key] = stored;
    }
    if (out_loaded) {
      out_loaded->push_back(stored);
    }
  }
  ++catalog_epoch_;
  spdlog::info("Loaded {} creatures from XML", result.creatures.size());
  return true;
}

const Domain::CreatureType *
ClientDataService::findCreatureTypeAnyKind(std::string_view name) const {
  const std::string key = Utils::toLowerAscii(name);
  const Domain::CreatureType *monster = nullptr;
  if (const auto it = monster_map_.find(key); it != monster_map_.end()) {
    monster = it->second;
  }
  const Domain::CreatureType *npc = nullptr;
  if (const auto it = npc_map_.find(key); it != npc_map_.end()) {
    npc = it->second;
  }
  if (hasCreatureAppearance(monster)) {
    return monster;
  }
  if (hasCreatureAppearance(npc)) {
    return npc;
  }
  if (monster) {
    return monster;
  }
  if (npc) {
    return npc;
  }
  const auto it = creature_map_.find(key);
  return (it != creature_map_.end()) ? it->second : nullptr;
}

const Domain::CreatureType *
ClientDataService::getCreatureType(const std::string &name) const {
  return findCreatureTypeAnyKind(name);
}

const Domain::CreatureType *
ClientDataService::getCreatureType(const std::string &name, bool isNpc) const {
  const std::string key = Utils::toLowerAscii(name);
  const auto &primary = isNpc ? npc_map_ : monster_map_;
  const auto it = primary.find(key);
  return (it != primary.end()) ? it->second : nullptr;
}

Domain::CreatureType *
ClientDataService::addMissingCreatureType(const std::string &name, bool isNpc) {
  const std::string key = Utils::toLowerAscii(name);
  auto &target = isNpc ? npc_map_ : monster_map_;
  if (auto it = target.find(key); it != target.end()) {
    return it->second;
  }
  auto placeholder = std::make_unique<Domain::CreatureType>();
  placeholder->name = name;
  placeholder->is_npc = isNpc;
  Domain::CreatureType *ptr = placeholder.get();
  target[key] = ptr;
  if (!isNpc || !creature_map_.contains(key)) {
    creature_map_[key] = ptr;
  }
  creatures_.push_back(std::move(placeholder));
  ++catalog_epoch_;
  return ptr;
}

} // namespace MapEditor::Services
