#include "BrushRegistry.h"

#include "Domain/Item.h"
#include "Domain/Outfit.h"
#include "Domain/IClientDataProvider.h"
#include "Domain/ItemFactory.h"
#include "Types/BorderBrush.h"
#include "Types/CreatureBrush.h"
#include "Types/PlaceholderBrush.h"
#include "Types/RawBrush.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <cstdio>
#include <limits>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Brushes {

namespace {

int brushBindingPriority(BrushType type) noexcept {
  switch (type) {
  case BrushType::Ground: return 4;
  case BrushType::Wall:
  case BrushType::WallDecoration:
  case BrushType::Table:
  case BrushType::Carpet:
  case BrushType::Door: return 3;
  case BrushType::Raw: return 1;
  default: return 2;
  }
}

void eraseMapValuesMatching(auto &map, const IBrush *brush) {
  std::erase_if(map,
                [brush](const auto &entry) { return entry.second == brush; });
}

[[nodiscard]] IBrush *
selectBestBinding(std::span<IBrush *const> candidates) noexcept {
  IBrush *replacement = nullptr;
  int bestPriority = std::numeric_limits<int>::min();
  for (IBrush *candidate : candidates) {
    if (candidate &&
        (!replacement ||
         brushBindingPriority(candidate->getType()) >= bestPriority)) {
      replacement = candidate;
      bestPriority = brushBindingPriority(candidate->getType());
    }
  }
  return replacement;
}

template <typename Ptr, typename Key>
void appendOwnedBrushes(
    std::vector<Ptr> &out,
    const std::map<Key, std::unique_ptr<IBrush>> &brushes) {
  for (const auto &[_, brush] : brushes) {
    if (brush) out.push_back(brush.get());
  }
}

void logNoexceptError(const char *prefix, const char *detail) noexcept {
  std::fputs(prefix, stderr);
  std::fputs(detail ? detail : "unknown exception", stderr);
  std::fputc('\n', stderr);
}

template <typename MapT>
[[nodiscard]] bool mapContainsValue(const MapT &map,
                                    const IBrush *brush) noexcept {
  return std::any_of(map.begin(), map.end(),
                     [brush](const auto &entry) { return entry.second == brush; });
}

} // namespace

BrushRegistry::BrushRegistry() noexcept {
  std::random_device rd;
  rng_.seed(rd());
}

BrushRegistry::~BrushRegistry() noexcept {
  bulk_tearing_down_ = true;
  try {
    notifyRegistryCleared();
    notifyBeforeRegistryDestroyed();
  } catch (const std::exception &e) {
    logNoexceptError(
        "[BrushRegistry] Listener threw during registry destruction: ",
        e.what());
  }
  lifecycle_listeners_.clear();
  clearMaterialContainers();
  external_brushes_.clear();
  external_brushes_by_name_.clear();
  brush_ids_.clear();
  brushes_by_id_.clear();
  tracked_brushes_.clear();
}

BrushRegistry::ListenerId
BrushRegistry::addLifecycleListener(LifecycleListener listener) {
  const ListenerId id = next_listener_id_++;
  lifecycle_listeners_.push_back(
      ListenerEntry{.id = id, .listener = std::move(listener), .active = true});
  return id;
}

void BrushRegistry::removeLifecycleListener(ListenerId id) noexcept {
  if (id == 0) {
    return;
  }
  if (listener_dispatch_depth_ == 0) {
    std::erase_if(lifecycle_listeners_,
                  [id](const ListenerEntry &entry) { return entry.id == id; });
    return;
  }
  for (auto &entry : lifecycle_listeners_) {
    if (entry.id == id) {
      entry.active = false;
      entry.listener = {};
      needs_listener_compact_ = true;
      break;
    }
  }
}

void BrushRegistry::compactListeners() noexcept {
  if (!needs_listener_compact_) {
    return;
  }
  std::erase_if(lifecycle_listeners_,
                [](const ListenerEntry &entry) { return !entry.active; });
  needs_listener_compact_ = false;
}

template <typename InvokeFn>
void BrushRegistry::dispatchListeners(InvokeFn &&invoke) {
  if (listener_suppression_depth_ > 0 || lifecycle_listeners_.empty()) {
    return;
  }
  struct DispatchScope {
    BrushRegistry &self;
    ~DispatchScope() noexcept {
      --self.listener_dispatch_depth_;
      if (self.listener_dispatch_depth_ == 0) {
        self.compactListeners();
      }
    }
  };
  ++listener_dispatch_depth_;
  DispatchScope scope{*this};

  const size_t initialCount = lifecycle_listeners_.size();
  for (size_t i = 0; i < initialCount; ++i) {
    if (!lifecycle_listeners_[i].active) {
      continue;
    }
    const LifecycleListener callback = lifecycle_listeners_[i].listener;
    invoke(callback);
  }
}

void BrushRegistry::notifyBeforeBrushDestroyed(const IBrush *brush) {
  if (!brush) return;
  dispatchListeners([brush](const LifecycleListener &l) {
    if (l.onBeforeBrushDestroyed) l.onBeforeBrushDestroyed(brush);
  });
}

void BrushRegistry::notifyRegistryCleared() {
  dispatchListeners([](const LifecycleListener &l) {
    if (l.onRegistryCleared) l.onRegistryCleared();
  });
}

void BrushRegistry::notifyBeforeRegistryDestroyed() {
  dispatchListeners([](const LifecycleListener &l) {
    if (l.onBeforeRegistryDestroyed) l.onBeforeRegistryDestroyed();
  });
}

std::string BrushRegistry::normalizeKey(std::string_view value) {
  return Utils::toLowerAscii(value);
}

BrushId BrushRegistry::assignFreshBrushId(IBrush *brush) {
  const BrushId id = nextBrushId_++;
  brush_ids_[brush] = id;
  brushes_by_id_[id] = brush;
  tracked_brushes_.insert(brush);
  return id;
}

void BrushRegistry::addBrush(std::unique_ptr<IBrush> brush) {
  if (!brush) return;

  const std::string name = brush->getName();
  const std::string normalizedName = normalizeKey(name);
  const auto *incomingCreature =
      brush->getType() == BrushType::Creature
          ? static_cast<const CreatureBrush *>(brush.get())
          : nullptr;
  auto &targetMap =
      incomingCreature
          ? (incomingCreature->isNpc() ? npc_brushes_ : monster_brushes_)
          : named_brushes_;

  if (auto existing = targetMap.find(normalizedName);
      existing != targetMap.end()) {
    spdlog::warn("[BrushRegistry] Overwriting existing {} brush with name: {}",
                 incomingCreature
                     ? (incomingCreature->isNpc() ? "NPC" : "monster")
                     : "named",
                 name);
    IBrush *oldBrush = existing->second.get();
    if (oldBrush && oldBrush != brush.get()) {
      notifyBeforeBrushDestroyed(oldBrush);
      unregisterAllBindingsForBrush(oldBrush);
      untrackAndEraseBrushId(oldBrush);
    }
  }

  auto *brushPtr = brush.get();
  targetMap[normalizedName] = std::move(brush);
  (void)assignFreshBrushId(brushPtr);
  if (incomingCreature) {
    auto &bindings = incomingCreature->isNpc() ? npc_creature_bindings_
                                               : creature_bindings_;
    bindings[normalizedName] = brushPtr;
  }
  ++brush_mutation_epoch_;
  ++named_brush_epoch_;
}

void BrushRegistry::onBrushDestroying(IBrush *brush) noexcept {
  if (!brush || bulk_tearing_down_ || tracked_brushes_.erase(brush) == 0) {
    return;
  }
  const bool wasRegistered =
      brush_ids_.contains(brush) ||
      std::find(external_brushes_.begin(), external_brushes_.end(), brush) !=
          external_brushes_.end();
  try {
    notifyBeforeBrushDestroyed(brush);
  } catch (const std::exception &e) {
    logNoexceptError(
        "[BrushRegistry] Listener threw in onBeforeBrushDestroyed: ",
        e.what());
  }
  unregisterAllBindingsForBrush(brush);
  untrackAndEraseBrushId(brush);
  if (wasRegistered) {
    ++brush_mutation_epoch_;
    ++named_brush_epoch_;
  }
}

void BrushRegistry::registerExternalBrush(IBrush *brush) {
  if (!brush) return;

  const auto normalizedName = normalizeKey(brush->getName());
  if (const auto ptrIt = brush_ids_.find(brush); ptrIt != brush_ids_.end()) {
    brushes_by_id_[ptrIt->second] = brush;
    tracked_brushes_.insert(brush);
    if (!normalizedName.empty()) {
      auto &slot = external_brushes_by_name_[normalizedName];
      if (slot != brush) {
        slot = brush;
        ++brush_mutation_epoch_;
        ++named_brush_epoch_;
      }
    }
    return;
  }

  (void)assignFreshBrushId(brush);
  if (!normalizedName.empty()) external_brushes_by_name_[normalizedName] = brush;
  if (std::find(external_brushes_.begin(), external_brushes_.end(), brush) ==
      external_brushes_.end()) {
    external_brushes_.push_back(brush);
  }
  ++brush_mutation_epoch_;
  ++named_brush_epoch_;
}

void BrushRegistry::unregisterExternalBrush(IBrush *brush) {
  if (!brush) return;
  const bool wasRegistered =
      brush_ids_.contains(brush) ||
      std::find(external_brushes_.begin(), external_brushes_.end(), brush) !=
          external_brushes_.end();
  if (!wasRegistered || tracked_brushes_.erase(brush) == 0) return;

  struct UnregisterScope {
    BrushRegistry &self;
    IBrush *target;
    ~UnregisterScope() noexcept {
      self.unregisterAllBindingsForBrush(target);
      self.untrackAndEraseBrushId(target);
      ++self.brush_mutation_epoch_;
      ++self.named_brush_epoch_;
    }
  } scope{*this, brush};

  notifyBeforeBrushDestroyed(brush);
}

IBrush *BrushRegistry::getBrush(const std::string &name) {
  const auto normalizedName = normalizeKey(name);
  if (const auto it = named_brushes_.find(normalizedName);
      it != named_brushes_.end()) {
    return it->second.get();
  }
  if (const auto extIt = external_brushes_by_name_.find(normalizedName);
      extIt != external_brushes_by_name_.end()) {
    return extIt->second;
  }
  const auto phIt = placeholder_brushes_.find(normalizedName);
  return phIt != placeholder_brushes_.end() ? phIt->second.get() : nullptr;
}

const IBrush *BrushRegistry::getBrush(const std::string &name) const {
  const auto normalizedName = normalizeKey(name);
  if (const auto it = named_brushes_.find(normalizedName);
      it != named_brushes_.end()) {
    return it->second.get();
  }
  if (const auto extIt = external_brushes_by_name_.find(normalizedName);
      extIt != external_brushes_by_name_.end()) {
    return extIt->second;
  }
  const auto phIt = placeholder_brushes_.find(normalizedName);
  return phIt != placeholder_brushes_.end() ? phIt->second.get() : nullptr;
}

IBrush *BrushRegistry::getOrCreateRAWBrush(uint16_t itemId) {
  if (const auto it = raw_brushes_.find(itemId); it != raw_brushes_.end()) {
    return it->second.get();
  }
  const Domain::ItemType *itemType =
      clientData_ ? clientData_->getItemTypeByServerId(itemId) : nullptr;
  auto brush = std::make_unique<RawBrush>(itemId, itemType);
  auto *ptr = brush.get();
  raw_brushes_[itemId] = std::move(brush);
  (void)assignFreshBrushId(ptr);
  registerItemBinding(itemId, ptr);
  ++brush_mutation_epoch_;
  return ptr;
}

IBrush *BrushRegistry::getOrCreatePlaceholderBrush(const std::string &name) {
  if (name.empty()) return nullptr;
  const auto normalizedName = normalizeKey(name);
  if (const auto it = placeholder_brushes_.find(normalizedName);
      it != placeholder_brushes_.end()) {
    return it->second.get();
  }
  auto placeholder = std::make_unique<PlaceholderBrush>(name);
  auto *ptr = placeholder.get();
  (void)assignFreshBrushId(ptr);
  placeholder_brushes_[normalizedName] = std::move(placeholder);
  return ptr;
}

void BrushRegistry::setClientDataService(
    const Domain::IClientDataProvider *clientData) {
  clientData_ = clientData;
  for (auto &[itemId, brush] : raw_brushes_) {
    if (brush && brush->getType() == BrushType::Raw) {
      static_cast<RawBrush *>(brush.get())
          ->setCachedType(
              clientData_ ? clientData_->getItemTypeByServerId(itemId)
                          : nullptr);
    }
  }
}

void BrushRegistry::registerItemBinding(uint16_t itemId, IBrush *brush) {
  if (!brush || itemId == 0) return;
  tracked_brushes_.insert(brush);
  auto &allBindings = item_bindings_all_[itemId];
  if (std::find(allBindings.begin(), allBindings.end(), brush) ==
      allBindings.end()) {
    allBindings.push_back(brush);
  }
  auto it = item_bindings_.find(itemId);
  if (it == item_bindings_.end() || !it->second ||
      brushBindingPriority(brush->getType()) >=
          brushBindingPriority(it->second->getType())) {
    item_bindings_[itemId] = brush;
  }
}

void BrushRegistry::unregisterItemBinding(uint16_t itemId, IBrush *brush) {
  if (!brush || itemId == 0) return;
  if (auto allIt = item_bindings_all_.find(itemId);
      allIt != item_bindings_all_.end()) {
    std::erase(allIt->second, brush);
    if (allIt->second.empty()) item_bindings_all_.erase(allIt);
  }

  if (const auto primaryIt = item_bindings_.find(itemId);
      primaryIt != item_bindings_.end() && primaryIt->second == brush) {
    IBrush *replacement = nullptr;
    if (const auto allIt = item_bindings_all_.find(itemId);
        allIt != item_bindings_all_.end()) {
      replacement = selectBestBinding(allIt->second);
    }
    if (replacement) {
      primaryIt->second = replacement;
    } else {
      item_bindings_.erase(primaryIt);
    }
  }

  if (!brush_ids_.contains(brush) && !hasAnyUnownedBinding(brush)) {
    tracked_brushes_.erase(brush);
  }
}

bool BrushRegistry::hasAnyUnownedBinding(const IBrush *brush) const noexcept {
  if (std::find(external_brushes_.begin(), external_brushes_.end(), brush) !=
      external_brushes_.end()) {
    return true;
  }
  if (mapContainsValue(item_bindings_, brush) ||
      mapContainsValue(creature_bindings_, brush) ||
      mapContainsValue(npc_creature_bindings_, brush) ||
      mapContainsValue(external_brushes_by_name_, brush)) {
    return true;
  }
  return std::any_of(item_bindings_all_.begin(), item_bindings_all_.end(),
                     [brush](const auto &entry) {
                       return std::find(entry.second.begin(),
                                        entry.second.end(),
                                        brush) != entry.second.end();
                     });
}

void BrushRegistry::untrackAndEraseBrushId(IBrush *brush) noexcept {
  if (!brush) return;
  if (const auto idIt = brush_ids_.find(brush); idIt != brush_ids_.end()) {
    brushes_by_id_.erase(idIt->second);
    brush_ids_.erase(idIt);
  }
  tracked_brushes_.erase(brush);
}

void BrushRegistry::unregisterAllBindingsForBrush(IBrush *brush) noexcept {
  if (!brush) return;
  for (auto it = item_bindings_all_.begin(); it != item_bindings_all_.end();) {
    const uint16_t itemId = it->first;
    auto &bindings = it->second;
    const size_t erasedCount = std::erase(bindings, brush);
    if (erasedCount > 0) {
      if (const auto primaryIt = item_bindings_.find(itemId);
          primaryIt != item_bindings_.end() && primaryIt->second == brush) {
        if (IBrush *replacement = selectBestBinding(bindings)) {
          primaryIt->second = replacement;
        } else {
          item_bindings_.erase(primaryIt);
        }
      }
    }
    if (bindings.empty()) {
      it = item_bindings_all_.erase(it);
    } else {
      ++it;
    }
  }
  eraseMapValuesMatching(item_bindings_, brush);
  eraseMapValuesMatching(creature_bindings_, brush);
  eraseMapValuesMatching(npc_creature_bindings_, brush);
  eraseMapValuesMatching(external_brushes_by_name_, brush);
  border_metadata_.unregisterBorderBrush(brush);
  std::erase(external_brushes_, brush);
}

void BrushRegistry::registerDuplicateBrushAlias(const std::string &baseName,
                                                const std::string &aliasName) {
  if (baseName.empty() || aliasName.empty()) return;
  auto &aliases = duplicate_brush_aliases_[normalizeKey(baseName)];
  if (std::find(aliases.begin(), aliases.end(), aliasName) == aliases.end()) {
    aliases.push_back(aliasName);
  }
}

std::vector<std::string>
BrushRegistry::getDuplicateBrushAliases(const std::string &baseName) const {
  const auto it = duplicate_brush_aliases_.find(normalizeKey(baseName));
  return it == duplicate_brush_aliases_.end() ? std::vector<std::string>{}
                                              : it->second;
}

void BrushRegistry::registerCreatureBinding(std::string_view creatureName,
                                            IBrush *brush) {
  if (!brush || creatureName.empty()) return;
  const bool isNpc =
      brush->getType() == BrushType::Creature &&
      static_cast<const CreatureBrush *>(brush)->isNpc();
  registerCreatureBinding(creatureName, brush, isNpc);
}

void BrushRegistry::registerCreatureBinding(std::string_view creatureName,
                                            IBrush *brush, bool isNpc) {
  if (!brush || creatureName.empty()) return;
  tracked_brushes_.insert(brush);
  auto &target = isNpc ? npc_creature_bindings_ : creature_bindings_;
  target[normalizeKey(creatureName)] = brush;
}

IBrush *BrushRegistry::getBrushForCreature(std::string_view creatureName,
                                           bool isNpc) {
  if (creatureName.empty()) return nullptr;
  const std::string key = normalizeKey(creatureName);
  const auto &bindings = isNpc ? npc_creature_bindings_ : creature_bindings_;
  if (const auto it = bindings.find(key); it != bindings.end()) {
    return it->second;
  }
  const auto &owned = isNpc ? npc_brushes_ : monster_brushes_;
  const auto it = owned.find(key);
  return it != owned.end() ? it->second.get() : nullptr;
}

const IBrush *BrushRegistry::getBrushForCreature(std::string_view creatureName,
                                                 bool isNpc) const {
  if (creatureName.empty()) return nullptr;
  const std::string key = normalizeKey(creatureName);
  const auto &bindings = isNpc ? npc_creature_bindings_ : creature_bindings_;
  if (const auto it = bindings.find(key); it != bindings.end()) {
    return it->second;
  }
  const auto &owned = isNpc ? npc_brushes_ : monster_brushes_;
  const auto it = owned.find(key);
  return it != owned.end() ? it->second.get() : nullptr;
}

IBrush *BrushRegistry::getBrushForCreatureAny(std::string_view creatureName) {
  if (auto *monster = getBrushForCreature(creatureName, false)) return monster;
  return getBrushForCreature(creatureName, true);
}

const IBrush *BrushRegistry::getBrushForCreatureAny(
    std::string_view creatureName) const {
  if (const auto *monster = getBrushForCreature(creatureName, false)) {
    return monster;
  }
  return getBrushForCreature(creatureName, true);
}

IBrush *BrushRegistry::upsertCreatureBrush(std::string_view creatureName,
                                           const Domain::Outfit &outfit,
                                           bool isNpc) {
  if (creatureName.empty()) return nullptr;
  const std::string key = normalizeKey(creatureName);
  auto &owned = isNpc ? npc_brushes_ : monster_brushes_;
  auto &bindings = isNpc ? npc_creature_bindings_ : creature_bindings_;
  if (const auto it = owned.find(key); it != owned.end()) {
    if (it->second && it->second->getType() == BrushType::Creature) {
      auto *existing = static_cast<CreatureBrush *>(it->second.get());
      existing->setOutfit(outfit);
      bindings[key] = existing;
      tracked_brushes_.insert(existing);
      ++brush_mutation_epoch_;
      return existing;
    }
  }
  auto created =
      std::make_unique<CreatureBrush>(std::string(creatureName), outfit, isNpc);
  IBrush *ptr = created.get();
  addBrush(std::move(created));
  return ptr;
}

IBrush *BrushRegistry::getBrushForItem(uint16_t itemId) {
  if (const auto it = item_bindings_.find(itemId); it != item_bindings_.end()) {
    return it->second;
  }
  const auto rawIt = raw_brushes_.find(itemId);
  return rawIt != raw_brushes_.end() ? rawIt->second.get() : nullptr;
}

const IBrush *BrushRegistry::getBrushForItem(uint16_t itemId) const {
  if (const auto it = item_bindings_.find(itemId); it != item_bindings_.end()) {
    return it->second;
  }
  const auto rawIt = raw_brushes_.find(itemId);
  return rawIt != raw_brushes_.end() ? rawIt->second.get() : nullptr;
}

std::vector<IBrush *> BrushRegistry::getBrushesForItem(uint16_t itemId) {
  if (const auto it = item_bindings_all_.find(itemId);
      it != item_bindings_all_.end()) {
    return it->second;
  }
  const auto rawIt = raw_brushes_.find(itemId);
  return rawIt != raw_brushes_.end() ? std::vector<IBrush *>{rawIt->second.get()}
                                     : std::vector<IBrush *>{};
}

std::vector<const IBrush *>
BrushRegistry::getBrushesForItem(uint16_t itemId) const {
  if (const auto it = item_bindings_all_.find(itemId);
      it != item_bindings_all_.end()) {
    return {it->second.begin(), it->second.end()};
  }
  const auto rawIt = raw_brushes_.find(itemId);
  return rawIt != raw_brushes_.end()
             ? std::vector<const IBrush *>{rawIt->second.get()}
             : std::vector<const IBrush *>{};
}

std::span<IBrush *const>
BrushRegistry::getRegisteredBrushesForItem(uint16_t itemId) noexcept {
  const auto it = item_bindings_all_.find(itemId);
  return it != item_bindings_all_.end()
             ? std::span<IBrush *const>{it->second.data(), it->second.size()}
             : std::span<IBrush *const>{};
}

std::span<const IBrush *const>
BrushRegistry::getRegisteredBrushesForItem(uint16_t itemId) const noexcept {
  const auto it = item_bindings_all_.find(itemId);
  return it != item_bindings_all_.end()
             ? std::span<const IBrush *const>{it->second.data(),
                                              it->second.size()}
             : std::span<const IBrush *const>{};
}

BrushId BrushRegistry::getBrushId(const IBrush *brush) const {
  if (!brush) return InvalidBrushId;
  const auto it = brush_ids_.find(brush);
  return it != brush_ids_.end() ? it->second : InvalidBrushId;
}

IBrush *BrushRegistry::getBrushById(BrushId brushId) {
  if (brushId == InvalidBrushId) return nullptr;
  const auto it = brushes_by_id_.find(brushId);
  return it != brushes_by_id_.end() ? it->second : nullptr;
}

const IBrush *BrushRegistry::getBrushById(BrushId brushId) const {
  if (brushId == InvalidBrushId) return nullptr;
  const auto it = brushes_by_id_.find(brushId);
  return it != brushes_by_id_.end() ? it->second : nullptr;
}

std::unique_ptr<Domain::Item>
BrushRegistry::createItem(uint16_t itemId,
                          std::optional<uint16_t> subtype) const {
  const auto *itemType =
      clientData_ ? clientData_->getItemTypeByServerId(itemId) : nullptr;
  return Domain::ItemFactory::create(
      itemId, itemType, Domain::ItemInitParams{.subtype = subtype});
}

void BrushRegistry::registerBorderTemplate(uint32_t id, BorderBlock border) {
  auto borderBrush =
      border_metadata_.registerTemplate(id, std::move(border), *this);
  if (!borderBrush) return;
  BorderBrush *rawPtr = borderBrush.get();
  addBrush(std::move(borderBrush));
  border_metadata_.registerBorderBrush(id, rawPtr);
}

std::vector<GroundBrush *>
BrushRegistry::getGroundBrushesUsingBorder(uint32_t borderId,
                                           uint16_t fallbackServerId) {
  std::vector<IBrush *> candidates;
  candidates.reserve(named_brushes_.size());
  appendOwnedBrushes<IBrush *>(candidates, named_brushes_);
  return border_metadata_.getGroundBrushesUsingBorder(
      borderId, fallbackServerId, candidates);
}

std::vector<const GroundBrush *>
BrushRegistry::getGroundBrushesUsingBorder(uint32_t borderId,
                                           uint16_t fallbackServerId) const {
  std::vector<const IBrush *> candidates;
  candidates.reserve(named_brushes_.size());
  appendOwnedBrushes<const IBrush *>(candidates, named_brushes_);
  return border_metadata_.getGroundBrushesUsingBorder(
      borderId, fallbackServerId, candidates);
}

void BrushRegistry::clearMaterialContainers() noexcept {
  struct BulkTeardownScope {
    bool &flag;
    bool prev;
    explicit BulkTeardownScope(bool &f) noexcept : flag(f), prev(f) {
      flag = true;
    }
    ~BulkTeardownScope() noexcept { flag = prev; }
  };
  BulkTeardownScope scope{bulk_tearing_down_};

  item_bindings_.clear();
  item_bindings_all_.clear();
  creature_bindings_.clear();
  npc_creature_bindings_.clear();
  border_metadata_.clear();
  duplicate_brush_aliases_.clear();
  tracked_brushes_.clear();
  named_brushes_.clear();
  monster_brushes_.clear();
  npc_brushes_.clear();
  raw_brushes_.clear();
  placeholder_brushes_.clear();
}

void BrushRegistry::clear() {
  notifyRegistryCleared();
  clearMaterialContainers();
  external_brushes_.clear();
  external_brushes_by_name_.clear();
  brush_ids_.clear();
  brushes_by_id_.clear();
  ++brush_mutation_epoch_;
  ++named_brush_epoch_;
}

void BrushRegistry::clearMaterials() {
  notifyRegistryCleared();

  std::unordered_map<const IBrush *, BrushId> preservedIds;
  std::unordered_map<BrushId, IBrush *> preservedById;
  std::unordered_set<const IBrush *> preservedTracked;
  preservedIds.reserve(external_brushes_.size());
  preservedById.reserve(external_brushes_.size());
  preservedTracked.reserve(external_brushes_.size());
  for (IBrush *brush : external_brushes_) {
    if (brush) {
      preservedTracked.insert(brush);
    }
    if (const auto it = brush ? brush_ids_.find(brush) : brush_ids_.end();
        it != brush_ids_.end()) {
      preservedIds.emplace(brush, it->second);
      preservedById.emplace(it->second, brush);
    }
  }

  clearMaterialContainers();
  brush_ids_ = std::move(preservedIds);
  brushes_by_id_ = std::move(preservedById);
  tracked_brushes_ = std::move(preservedTracked);
  ++brush_mutation_epoch_;
  ++named_brush_epoch_;
}

std::vector<IBrush *> BrushRegistry::getAllBrushes() {
  std::vector<IBrush *> result;
  result.reserve(named_brushes_.size() + monster_brushes_.size() +
                 npc_brushes_.size() + raw_brushes_.size() +
                 external_brushes_.size());
  appendOwnedBrushes<IBrush *>(result, named_brushes_);
  appendOwnedBrushes<IBrush *>(result, monster_brushes_);
  appendOwnedBrushes<IBrush *>(result, npc_brushes_);
  appendOwnedBrushes<IBrush *>(result, raw_brushes_);
  for (auto *brush : external_brushes_) {
    if (brush) result.push_back(brush);
  }
  return result;
}

std::vector<const IBrush *> BrushRegistry::getAllBrushes() const {
  std::vector<const IBrush *> result;
  result.reserve(named_brushes_.size() + monster_brushes_.size() +
                 npc_brushes_.size() + raw_brushes_.size() +
                 external_brushes_.size());
  appendOwnedBrushes<const IBrush *>(result, named_brushes_);
  appendOwnedBrushes<const IBrush *>(result, monster_brushes_);
  appendOwnedBrushes<const IBrush *>(result, npc_brushes_);
  appendOwnedBrushes<const IBrush *>(result, raw_brushes_);
  for (const auto *brush : external_brushes_) {
    if (brush) result.push_back(brush);
  }
  return result;
}

std::vector<IBrush *> BrushRegistry::getNamedBrushes() {
  std::vector<IBrush *> result;
  result.reserve(named_brushes_.size() + monster_brushes_.size() +
                 npc_brushes_.size());
  appendOwnedBrushes<IBrush *>(result, named_brushes_);
  appendOwnedBrushes<IBrush *>(result, monster_brushes_);
  appendOwnedBrushes<IBrush *>(result, npc_brushes_);
  return result;
}

std::vector<const IBrush *> BrushRegistry::getNamedBrushes() const {
  std::vector<const IBrush *> result;
  result.reserve(named_brushes_.size() + monster_brushes_.size() +
                 npc_brushes_.size());
  appendOwnedBrushes<const IBrush *>(result, named_brushes_);
  appendOwnedBrushes<const IBrush *>(result, monster_brushes_);
  appendOwnedBrushes<const IBrush *>(result, npc_brushes_);
  return result;
}

} // namespace MapEditor::Brushes
