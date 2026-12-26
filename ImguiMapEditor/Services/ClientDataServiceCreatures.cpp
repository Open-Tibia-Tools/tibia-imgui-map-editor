#include "Services/ClientDataService.h"

#include "Domain/Outfit.h"
#include "IO/CreatureXmlReader.h"
#include "Utils/AsciiStringUtils.h"
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>

namespace MapEditor::Services {
namespace {

[[nodiscard]] bool hasCreatureAppearance(const Domain::CreatureType *type) noexcept {
  return type && Domain::hasAppearance(type->outfit);
}

[[nodiscard]] bool isOutfitValidForDat(const ClientDataService &cds,
                                       const Domain::Outfit &outfit,
                                       bool hasDatOutfits) noexcept {
  if (!Domain::hasAppearance(outfit)) {
    return false;
  }
  if (outfit.lookType == 0 && outfit.lookItem != 0) {
    return true;
  }
  return !hasDatOutfits || cds.getOutfitData(outfit.lookType) != nullptr;
}

[[nodiscard]] Domain::Outfit sanitizeLoadedOutfit(const ClientDataService &cds,
                                                  const Domain::Outfit &outfit,
                                                  bool hasDatOutfits,
                                                  size_t &substitutedCount) noexcept {
  if (outfit.lookItem == 0 &&
      (outfit.lookType == 0 ||
       (hasDatOutfits && cds.getOutfitData(outfit.lookType) == nullptr))) {
    ++substitutedCount;
    return Domain::kDefaultUnknownCreatureOutfit;
  }
  return outfit;
}

} // namespace

Domain::CreatureType *
ClientDataService::upsertCreatureType(const Domain::CreatureType &def,
                                      bool standard) {
  if (def.name.empty()) {
    return nullptr;
  }
  const bool has_dat_outfits = loaded_ || !outfits_.empty();
  size_t substituted = 0;

  Domain::CreatureType normalized = def;
  normalized.missing = false;
  normalized.standard = standard;
  normalized.outfit =
      sanitizeLoadedOutfit(*this, def.outfit, has_dat_outfits, substituted);

  const std::string key = Utils::toLowerAscii(normalized.name);
  auto &primary_map = normalized.is_npc ? npc_map_ : monster_map_;
  Domain::CreatureType *stored = nullptr;
  if (auto it = primary_map.find(key); it != primary_map.end() && it->second) {
    *it->second = normalized;
    stored = it->second;
  } else {
    auto created = std::make_unique<Domain::CreatureType>(std::move(normalized));
    stored = created.get();
    primary_map[key] = stored;
    creatures_.push_back(std::move(created));
  }
  if (!stored->is_npc || !creature_map_.contains(key)) {
    creature_map_[key] = stored;
  }
  ++catalog_epoch_;
  return stored;
}

bool ClientDataService::loadCreatureData(
    const std::filesystem::path &creatures_xml_path,
    std::vector<const Domain::CreatureType *> *out_loaded,
    bool standard) {
  auto result = IO::CreatureXmlReader::read(creatures_xml_path);
  if (!result.success) {
    spdlog::error("Failed to load creatures.xml: {}", result.error);
    return false;
  }
  if (out_loaded) {
    out_loaded->clear();
    out_loaded->reserve(result.creatures.size());
  }

  const bool has_dat_outfits = loaded_ || !outfits_.empty();
  size_t substituted_count = 0;

  for (auto &creature : result.creatures) {
    if (!creature) {
      continue;
    }
    creature->missing = false;
    creature->standard = standard;
    creature->outfit = sanitizeLoadedOutfit(*this, creature->outfit,
                                            has_dat_outfits, substituted_count);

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
  if (substituted_count > 0) {
    spdlog::debug(
        "Substituted default citizen outfit (lookType={}) for {} creature(s) with missing/invalid lookType",
        Domain::kDefaultUnknownCreatureOutfit.lookType, substituted_count);
  }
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
  placeholder->missing = true;
  placeholder->standard = false;
  placeholder->outfit = Domain::kDefaultUnknownCreatureOutfit;
  Domain::CreatureType *ptr = placeholder.get();
  target[key] = ptr;
  if (!isNpc || !creature_map_.contains(key)) {
    creature_map_[key] = ptr;
  }
  creatures_.push_back(std::move(placeholder));
  ++catalog_epoch_;
  return ptr;
}

bool ClientDataService::hasMissingCreatureTypes() const noexcept {
  for (const auto &creature : creatures_) {
    if (creature && creature->missing) {
      return true;
    }
  }
  return false;
}

std::vector<const Domain::CreatureType *>
ClientDataService::getMissingCreatureTypes() const {
  std::vector<const Domain::CreatureType *> missing;
  for (const auto &creature : creatures_) {
    if (creature && creature->missing) {
      missing.push_back(creature.get());
    }
  }
  return missing;
}

const Domain::Outfit *ClientDataService::resolveCreatureDisplayOutfitPtr(
    const Domain::Outfit *instanceOutfit, std::string_view name,
    bool isNpc) const {
  const bool has_dat_outfits = loaded_ || !outfits_.empty();

  if (instanceOutfit &&
      isOutfitValidForDat(*this, *instanceOutfit, has_dat_outfits)) {
    return instanceOutfit;
  }

  if (!name.empty()) {
    const std::string key = Utils::toLowerAscii(name);
    const auto &primary = isNpc ? npc_map_ : monster_map_;
    if (const auto it = primary.find(key);
        it != primary.end() && it->second &&
        isOutfitValidForDat(*this, it->second->outfit, has_dat_outfits)) {
      return &it->second->outfit;
    }
  }

  if (!has_dat_outfits ||
      getOutfitData(Domain::kDefaultUnknownCreatureOutfit.lookType) != nullptr) {
    return &Domain::kDefaultUnknownCreatureOutfit;
  }
  return nullptr;
}

Domain::Outfit ClientDataService::resolveCreatureDisplayOutfit(
    const Domain::Outfit &instanceOutfit, std::string_view name,
    bool isNpc) const {
  const Domain::Outfit *resolved =
      resolveCreatureDisplayOutfitPtr(&instanceOutfit, name, isNpc);
  return resolved ? *resolved : Domain::Outfit{};
}

} // namespace MapEditor::Services
