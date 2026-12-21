#include "Services/ClientDataService.h"

#include "IO/CreatureXmlReader.h"
#include <algorithm>
#include <cctype>
#include <spdlog/spdlog.h>

namespace MapEditor::Services {
namespace {

std::string toLowerCreatureKey(const std::string &str) {
  std::string out = str;
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return out;
}

} // namespace

bool ClientDataService::loadCreatureData(
    const std::filesystem::path &creatures_xml_path) {
  auto result = IO::CreatureXmlReader::read(creatures_xml_path);
  if (!result.success) {
    spdlog::error("Failed to load creatures.xml: {}", result.error);
    return false;
  }
  for (auto &creature : result.creatures) {
    const std::string key = toLowerCreatureKey(creature->name);
    if (creature->is_npc) {
      npc_map_[key] = creature.get();
      if (!creature_map_.contains(key)) {
        creature_map_[key] = creature.get();
      }
    } else {
      monster_map_[key] = creature.get();
      creature_map_[key] = creature.get();
    }
    creatures_.push_back(std::move(creature));
  }
  spdlog::info("Loaded {} creatures from XML", result.creatures.size());
  return true;
}

const Domain::CreatureType *
ClientDataService::getCreatureType(const std::string &name) const {
  const std::string key = toLowerCreatureKey(name);
  if (auto it = monster_map_.find(key); it != monster_map_.end()) {
    return it->second;
  }
  if (auto it = npc_map_.find(key); it != npc_map_.end()) {
    return it->second;
  }
  auto it = creature_map_.find(key);
  return (it != creature_map_.end()) ? it->second : nullptr;
}

const Domain::CreatureType *
ClientDataService::getCreatureType(const std::string &name, bool isNpc) const {
  const std::string key = toLowerCreatureKey(name);
  const auto &primary = isNpc ? npc_map_ : monster_map_;
  if (auto it = primary.find(key); it != primary.end()) {
    return it->second;
  }
  auto it = creature_map_.find(key);
  return (it != creature_map_.end()) ? it->second : nullptr;
}

Domain::CreatureType *
ClientDataService::addMissingCreatureType(const std::string &name, bool isNpc) {
  const std::string key = toLowerCreatureKey(name);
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
  return ptr;
}

} // namespace MapEditor::Services
