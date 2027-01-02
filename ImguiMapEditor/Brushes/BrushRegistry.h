#pragma once

#include "Brushes/BorderMetadataStore.h"
#include "Core/BrushId.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Data/BorderBlock.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class IClientDataProvider;
class Item;
class ItemDefinitionStore;
struct Outfit;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

class BorderBrush;
class GroundBrush;

/**
 * Central registry for all brushes.
 * Owns brush instances in strictly separated typed namespaces and delegates
 * border template / metadata queries to BorderMetadataStore.
 */
class BrushRegistry {
public:
  using BorderItemMetadata = BorderMetadataStore::BorderItemMetadata;
  using ListenerId = uint64_t;
  struct LifecycleListener {
    std::function<void(const IBrush *)> onBeforeBrushDestroyed;
    std::function<void()> onRegistryCleared;
    std::function<void()> onBeforeRegistryDestroyed;
  };

  class ScopedListenerSuppression {
  public:
    explicit ScopedListenerSuppression(BrushRegistry &registry) noexcept
        : registry_(registry) {
      ++registry_.listener_suppression_depth_;
    }
    ~ScopedListenerSuppression() noexcept {
      --registry_.listener_suppression_depth_;
    }
    ScopedListenerSuppression(const ScopedListenerSuppression &) = delete;
    ScopedListenerSuppression &
    operator=(const ScopedListenerSuppression &) = delete;

  private:
    BrushRegistry &registry_;
  };

  BrushRegistry() noexcept;
  ~BrushRegistry() noexcept;

  BrushRegistry(const BrushRegistry &) = delete;
  BrushRegistry &operator=(const BrushRegistry &) = delete;

  std::mt19937 &getRng() noexcept { return rng_; }

  [[nodiscard]] ListenerId addLifecycleListener(LifecycleListener listener);
  void removeLifecycleListener(ListenerId id) noexcept;

  // ========== Brush Management ==========

  void addBrush(std::unique_ptr<IBrush> brush);
  void onBrushDestroying(IBrush *brush) noexcept;
  void registerExternalBrush(IBrush *brush);
  void unregisterExternalBrush(IBrush *brush);

  IBrush *getBrush(const std::string &name);
  const IBrush *getBrush(const std::string &name) const;
  IBrush *getOrCreateRAWBrush(uint16_t itemId);
  IBrush *getOrCreatePlaceholderBrush(const std::string &name);

  void setClientDataService(const Domain::IClientDataProvider *clientData);
  const Domain::IClientDataProvider *getClientDataService() const {
    return clientData_;
  }

  void registerItemBinding(uint16_t itemId, IBrush *brush);
  void unregisterItemBinding(uint16_t itemId, IBrush *brush);
  void registerDuplicateBrushAlias(const std::string &baseName,
                                   const std::string &aliasName);
  [[nodiscard]] std::vector<std::string>
  getDuplicateBrushAliases(const std::string &baseName) const;

  void registerCreatureBinding(std::string_view creatureName, IBrush *brush);
  void registerCreatureBinding(std::string_view creatureName, IBrush *brush,
                               bool isNpc);
  [[nodiscard]] IBrush *getBrushForCreature(std::string_view creatureName,
                                            bool isNpc);
  [[nodiscard]] const IBrush *getBrushForCreature(std::string_view creatureName,
                                                  bool isNpc) const;
  [[nodiscard]] IBrush *getBrushForCreatureAny(std::string_view creatureName);
  [[nodiscard]] const IBrush *
  getBrushForCreatureAny(std::string_view creatureName) const;
  IBrush *upsertCreatureBrush(std::string_view creatureName,
                              const Domain::Outfit &outfit, bool isNpc);

  IBrush *getBrushForItem(uint16_t itemId);
  const IBrush *getBrushForItem(uint16_t itemId) const;
  std::vector<IBrush *> getBrushesForItem(uint16_t itemId);
  std::vector<const IBrush *> getBrushesForItem(uint16_t itemId) const;
  [[nodiscard]] std::span<IBrush *const>
  getRegisteredBrushesForItem(uint16_t itemId) noexcept;
  [[nodiscard]] std::span<const IBrush *const>
  getRegisteredBrushesForItem(uint16_t itemId) const noexcept;

  BrushId getBrushId(const IBrush *brush) const;
  IBrush *getBrushById(BrushId brushId);
  const IBrush *getBrushById(BrushId brushId) const;

  std::unique_ptr<Domain::Item>
  createItem(uint16_t itemId,
             std::optional<uint16_t> subtype = std::nullopt) const;

  // ========== Border Metadata Forwarding ==========

  void registerBorderTemplate(uint32_t id, BorderBlock border);
  void registerWallHateMeItem(uint16_t itemId) {
    border_metadata_.registerWallHateMeItem(itemId);
  }
  [[nodiscard]] bool isWallHateMeItem(uint16_t itemId) const noexcept {
    return border_metadata_.isWallHateMeItem(itemId);
  }
  [[nodiscard]] bool isRegisteredBorderItem(uint16_t itemId) const {
    return border_metadata_.isRegisteredBorderItem(
        itemId, getRegisteredBrushesForItem(itemId));
  }
  [[nodiscard]] bool isOptionalBorderItem(uint16_t itemId) const {
    if (border_metadata_.hasOptionalItemBit(itemId)) {
      return true;
    }
    if (!border_metadata_.hasAnyItemMetadataBit(itemId)) {
      return false;
    }
    return border_metadata_.isOptionalBorderItem(
        itemId, getRegisteredBrushesForItem(itemId));
  }
  void registerBorderBlockMetadata(const BorderBlock &border) {
    border_metadata_.registerBlockMetadata(border);
  }
  const BorderBlock *getBorderTemplate(uint32_t id) const {
    return border_metadata_.getTemplate(id);
  }
  [[nodiscard]] BorderBrush *getBorderBrush(uint32_t borderId) noexcept {
    return border_metadata_.getBorderBrush(borderId);
  }
  [[nodiscard]] const BorderBrush *
  getBorderBrush(uint32_t borderId) const noexcept {
    return border_metadata_.getBorderBrush(borderId);
  }
  [[nodiscard]] std::vector<GroundBrush *>
  getGroundBrushesUsingBorder(uint32_t borderId,
                              uint16_t fallbackServerId = 0);
  [[nodiscard]] std::vector<const GroundBrush *>
  getGroundBrushesUsingBorder(uint32_t borderId,
                              uint16_t fallbackServerId = 0) const;
  const BorderItemMetadata *getBorderItemMetadata(uint16_t itemId) const {
    return border_metadata_.getItemMetadata(itemId);
  }
  void bindBorderMetadataToStore(Domain::ItemDefinitionStore &store) const {
    border_metadata_.bindBorderMetadataToStore(store);
  }

  // ========== Clearing & Enumeration ==========

  void clear();
  void clearMaterials();

  [[nodiscard]] uint64_t getMutationEpoch() const noexcept {
    return brush_mutation_epoch_;
  }
  [[nodiscard]] uint64_t getNamedBrushEpoch() const noexcept {
    return named_brush_epoch_;
  }

  std::vector<IBrush *> getAllBrushes();
  std::vector<const IBrush *> getAllBrushes() const;
  [[nodiscard]] std::vector<IBrush *> getNamedBrushes();
  [[nodiscard]] std::vector<const IBrush *> getNamedBrushes() const;

private:
  struct ListenerEntry {
    ListenerId id = 0;
    LifecycleListener listener;
    bool active = true;
  };

  static std::string normalizeKey(std::string_view value);
  BrushId assignFreshBrushId(IBrush *brush);
  void clearMaterialContainers() noexcept;
  void unregisterAllBindingsForBrush(IBrush *brush) noexcept;
  void untrackAndEraseBrushId(IBrush *brush) noexcept;
  [[nodiscard]] bool hasAnyUnownedBinding(const IBrush *brush) const noexcept;
  void compactListeners() noexcept;
  template <typename InvokeFn> void dispatchListeners(InvokeFn &&invoke);
  void notifyBeforeBrushDestroyed(const IBrush *brush);
  void notifyRegistryCleared();
  void notifyBeforeRegistryDestroyed();

  std::map<std::string, std::unique_ptr<IBrush>> named_brushes_;
  std::map<std::string, std::unique_ptr<IBrush>> monster_brushes_;
  std::map<std::string, std::unique_ptr<IBrush>> npc_brushes_;
  std::map<uint16_t, std::unique_ptr<IBrush>> raw_brushes_;
  std::map<std::string, std::unique_ptr<IBrush>> placeholder_brushes_;
  std::vector<IBrush *> external_brushes_;
  std::unordered_map<std::string, IBrush *> external_brushes_by_name_;
  std::unordered_map<uint16_t, IBrush *> item_bindings_;
  std::unordered_map<uint16_t, std::vector<IBrush *>> item_bindings_all_;
  std::unordered_map<std::string, IBrush *> creature_bindings_;
  std::unordered_map<std::string, IBrush *> npc_creature_bindings_;
  BorderMetadataStore border_metadata_;
  std::unordered_map<const IBrush *, BrushId> brush_ids_;
  std::unordered_map<BrushId, IBrush *> brushes_by_id_;
  std::unordered_set<const IBrush *> tracked_brushes_;
  std::unordered_map<std::string, std::vector<std::string>>
      duplicate_brush_aliases_;
  std::vector<ListenerEntry> lifecycle_listeners_;
  size_t listener_dispatch_depth_ = 0;
  size_t listener_suppression_depth_ = 0;
  bool needs_listener_compact_ = false;
  bool bulk_tearing_down_ = false;
  ListenerId next_listener_id_ = 1;
  BrushId nextBrushId_ = 1;
  uint64_t brush_mutation_epoch_ = 1;
  uint64_t named_brush_epoch_ = 1;
  const Domain::IClientDataProvider *clientData_ = nullptr;
  std::mt19937 rng_;
};

} // namespace MapEditor::Brushes
