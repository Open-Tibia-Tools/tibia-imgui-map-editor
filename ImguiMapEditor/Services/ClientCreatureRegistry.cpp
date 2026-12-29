#include "Services/ClientCreatureRegistry.h"

#include "IO/CreatureXmlReader.h"
#include "IO/MountXmlReader.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <limits>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Services {
namespace {

constexpr uint32_t kInvalidOutfitIndex = std::numeric_limits<uint32_t>::max();
constexpr uint32_t kMaxFlatOutfitId = 65535u;

[[nodiscard]] bool hasCreatureAppearance(
    const Domain::CreatureType *type) noexcept {
  return type && Domain::hasAppearance(type->outfit);
}

} // namespace

bool ClientCreatureRegistry::isOutfitValidForDat(
    const Domain::Outfit &outfit, bool has_dat_outfits) const noexcept {
  if (!Domain::hasAppearance(outfit)) {
    return false;
  }
  if (outfit.lookType == 0 && outfit.lookItem != 0) {
    return true;
  }
  return !has_dat_outfits || getOutfitData(outfit.lookType) != nullptr;
}

Domain::Outfit ClientCreatureRegistry::sanitizeLoadedOutfit(
    const Domain::Outfit &outfit,
    bool has_dat_outfits,
    size_t &substituted_count) const noexcept {
  if (outfit.lookItem == 0 &&
      (outfit.lookType == 0 ||
       (has_dat_outfits && getOutfitData(outfit.lookType) == nullptr))) {
    ++substituted_count;
    return Domain::kDefaultUnknownCreatureOutfit;
  }
  return outfit;
}

Domain::CreatureType *ClientCreatureRegistry::upsertCreatureType(
    const Domain::CreatureType &def, bool standard, bool client_loaded) {
  if (def.name.empty()) {
    return nullptr;
  }
  const bool has_dat_outfits = hasDatOutfits(client_loaded);
  size_t substituted = 0;

  Domain::CreatureType normalized = def;
  normalized.missing = false;
  normalized.standard = standard;
  normalized.outfit =
      sanitizeLoadedOutfit(def.outfit, has_dat_outfits, substituted);

  const std::string key = Utils::toLowerAscii(normalized.name);
  auto &primary_map = normalized.is_npc ? npc_map_ : monster_map_;
  Domain::CreatureType *stored = nullptr;
  if (auto it = primary_map.find(key); it != primary_map.end() && it->second) {
    *it->second = std::move(normalized);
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
  return stored;
}

bool ClientCreatureRegistry::loadCreatureData(
    const std::filesystem::path &creatures_xml_path,
    std::vector<const Domain::CreatureType *> *out_loaded,
    bool standard,
    bool client_loaded) {
  auto result = IO::CreatureXmlReader::read(creatures_xml_path);
  if (!result.success) {
    spdlog::error("Failed to load creatures.xml: {}", result.error);
    return false;
  }
  if (out_loaded) {
    out_loaded->clear();
    out_loaded->reserve(result.creatures.size());
  }

  const bool has_dat_outfits = hasDatOutfits(client_loaded);
  size_t substituted_count = 0;

  for (auto &creature : result.creatures) {
    if (!creature) {
      continue;
    }
    creature->missing = false;
    creature->standard = standard;
    creature->outfit = sanitizeLoadedOutfit(creature->outfit, has_dat_outfits,
                                            substituted_count);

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
  if (substituted_count > 0) {
    spdlog::debug(
        "Substituted default citizen outfit (lookType={}) for {} creature(s) with missing/invalid lookType",
        Domain::kDefaultUnknownCreatureOutfit.lookType, substituted_count);
  }
  spdlog::info("Loaded {} creatures from XML", result.creatures.size());
  return true;
}

const Domain::CreatureType *
ClientCreatureRegistry::findCreatureTypeAnyKind(std::string_view name) const {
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
ClientCreatureRegistry::getCreatureType(const std::string &name) const {
  return findCreatureTypeAnyKind(name);
}

const Domain::CreatureType *
ClientCreatureRegistry::getCreatureType(const std::string &name,
                                        bool is_npc) const {
  const std::string key = Utils::toLowerAscii(name);
  const auto &primary = is_npc ? npc_map_ : monster_map_;
  const auto it = primary.find(key);
  return (it != primary.end()) ? it->second : nullptr;
}

ClientCreatureRegistry::MissingCreatureResult
ClientCreatureRegistry::addMissingCreatureType(const std::string &name,
                                               bool is_npc) {
  const std::string key = Utils::toLowerAscii(name);
  auto &target = is_npc ? npc_map_ : monster_map_;
  if (auto it = target.find(key); it != target.end()) {
    return {.creature = it->second, .inserted = false};
  }
  auto placeholder = std::make_unique<Domain::CreatureType>();
  placeholder->name = name;
  placeholder->is_npc = is_npc;
  placeholder->missing = true;
  placeholder->standard = false;
  placeholder->outfit = Domain::kDefaultUnknownCreatureOutfit;
  Domain::CreatureType *ptr = placeholder.get();
  target[key] = ptr;
  if (!is_npc || !creature_map_.contains(key)) {
    creature_map_[key] = ptr;
  }
  creatures_.push_back(std::move(placeholder));
  return {.creature = ptr, .inserted = true};
}

bool ClientCreatureRegistry::hasMissingCreatureTypes() const noexcept {
  for (const auto &creature : creatures_) {
    if (creature && creature->missing) {
      return true;
    }
  }
  return false;
}

std::vector<const Domain::CreatureType *>
ClientCreatureRegistry::getMissingCreatureTypes() const {
  std::vector<const Domain::CreatureType *> missing;
  for (const auto &creature : creatures_) {
    if (creature && creature->missing) {
      missing.push_back(creature.get());
    }
  }
  return missing;
}

const Domain::Outfit *ClientCreatureRegistry::resolveCreatureDisplayOutfitPtr(
    const Domain::Outfit *instance_outfit,
    std::string_view name,
    bool is_npc,
    bool client_loaded) const {
  const bool has_dat_outfits = hasDatOutfits(client_loaded);

  if (instance_outfit &&
      isOutfitValidForDat(*instance_outfit, has_dat_outfits)) {
    return instance_outfit;
  }

  if (!name.empty()) {
    const std::string key = Utils::toLowerAscii(name);
    const auto &primary = is_npc ? npc_map_ : monster_map_;
    if (const auto it = primary.find(key);
        it != primary.end() && it->second &&
        isOutfitValidForDat(it->second->outfit, has_dat_outfits)) {
      return &it->second->outfit;
    }
  }

  if (!has_dat_outfits ||
      getOutfitData(Domain::kDefaultUnknownCreatureOutfit.lookType) != nullptr) {
    return &Domain::kDefaultUnknownCreatureOutfit;
  }
  return nullptr;
}

Domain::Outfit ClientCreatureRegistry::resolveCreatureDisplayOutfit(
    const Domain::Outfit &instance_outfit,
    std::string_view name,
    bool is_npc,
    bool client_loaded) const {
  const Domain::Outfit *resolved = resolveCreatureDisplayOutfitPtr(
      &instance_outfit, name, is_npc, client_loaded);
  return resolved ? *resolved : Domain::Outfit{};
}

bool ClientCreatureRegistry::loadMountData(
    const std::filesystem::path &mounts_xml_path) {
  auto result = IO::MountXmlReader::read(mounts_xml_path);
  if (!result.success) {
    spdlog::error("Failed to load mounts.xml: {}", result.error);
    return false;
  }
  mounts_ = std::move(result.mounts);
  mount_by_client_id_.clear();
  mount_by_client_id_.reserve(mounts_.size());
  for (size_t i = 0; i < mounts_.size(); ++i) {
    mount_by_client_id_.emplace(mounts_[i].client_id, i);
  }
  spdlog::info("Loaded {} mounts from {}", mounts_.size(),
               Utils::fromUtf8Path(mounts_xml_path));
  return true;
}

const Domain::MountDefinition *
ClientCreatureRegistry::getMountByClientId(uint16_t client_id) const {
  const auto it = mount_by_client_id_.find(client_id);
  return (it != mount_by_client_id_.end()) ? &mounts_[it->second] : nullptr;
}

void ClientCreatureRegistry::setOutfits(std::vector<IO::ClientItem> outfits) {
  outfits_ = std::move(outfits);
  outfits_by_id_cache_.clear();
  outfits_cache_dirty_ = true;
  outfit_index_.clear();
  outfit_flat_index_.clear();

  uint32_t max_outfit_id = 0;
  for (const auto &o : outfits_) {
    if (o.id <= kMaxFlatOutfitId) {
      max_outfit_id = std::max(max_outfit_id, o.id);
    }
  }
  outfit_flat_index_.assign(static_cast<size_t>(max_outfit_id) + 1u,
                            kInvalidOutfitIndex);
  outfit_index_.reserve(outfits_.size());
  for (size_t i = 0; i < outfits_.size(); ++i) {
    const uint32_t id = outfits_[i].id;
    if (id < outfit_flat_index_.size()) {
      outfit_flat_index_[id] = static_cast<uint32_t>(i);
    } else {
      outfit_index_[id] = i;
    }
  }
}

void ClientCreatureRegistry::registerOutfitData(IO::ClientItem outfit) {
  const uint32_t id = outfit.id;
  if (id < outfit_flat_index_.size() &&
      outfit_flat_index_[id] != kInvalidOutfitIndex) {
    outfits_[outfit_flat_index_[id]] = std::move(outfit);
  } else if (auto it = outfit_index_.find(id); it != outfit_index_.end()) {
    outfits_[it->second] = std::move(outfit);
  } else {
    const size_t idx = outfits_.size();
    outfits_.push_back(std::move(outfit));
    if (id <= kMaxFlatOutfitId) {
      if (id >= outfit_flat_index_.size()) {
        outfit_flat_index_.resize(static_cast<size_t>(id) + 1u,
                                  kInvalidOutfitIndex);
      }
      outfit_flat_index_[id] = static_cast<uint32_t>(idx);
    } else {
      outfit_index_[id] = idx;
    }
  }
  outfits_cache_dirty_ = true;
}

const IO::ClientItem *
ClientCreatureRegistry::getOutfitData(uint32_t look_type) const {
  if (look_type < outfit_flat_index_.size()) {
    const uint32_t idx = outfit_flat_index_[look_type];
    return (idx != kInvalidOutfitIndex) ? &outfits_[idx] : nullptr;
  }
  const auto it = outfit_index_.find(look_type);
  return (it != outfit_index_.end()) ? &outfits_[it->second] : nullptr;
}

const std::unordered_map<uint16_t, IO::ClientItem> &
ClientCreatureRegistry::getOutfits() const {
  if (outfits_cache_dirty_) {
    outfits_by_id_cache_.clear();
    outfits_by_id_cache_.reserve(outfits_.size());
    for (const auto &outfit : outfits_) {
      if (outfit.id <= std::numeric_limits<uint16_t>::max()) {
        outfits_by_id_cache_[static_cast<uint16_t>(outfit.id)] = outfit;
      }
    }
    outfits_cache_dirty_ = false;
  }
  return outfits_by_id_cache_;
}

void ClientCreatureRegistry::clear() {
  creatures_.clear();
  creature_map_.clear();
  monster_map_.clear();
  npc_map_.clear();
  mounts_.clear();
  mount_by_client_id_.clear();
  outfits_.clear();
  outfits_by_id_cache_.clear();
  outfits_cache_dirty_ = true;
  outfit_flat_index_.clear();
  outfit_index_.clear();
}

} // namespace MapEditor::Services
