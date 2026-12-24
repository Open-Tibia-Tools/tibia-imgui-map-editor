#pragma once
#include "Brushes/Core/BrushId.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Data/BorderBlock.h"
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor::Domain {
class Item;
class ItemDefinitionStore;
class Tile;
class ChunkedMap;
}

namespace MapEditor::Services {
class ClientDataService;
}

namespace MapEditor::Brushes {

class BorderBrush;
class GroundBrush;

/**
 * Central registry for all brushes.
 * Manages brush ownership and lookup.
 *
 * NOTE: Tileset management is now handled by Domain::Tileset::TilesetRegistry.
 * This class only handles brush instances.
 */
class BrushRegistry {
public:
  struct BorderItemMetadata {
    uint16_t group = 0;
    EdgeType alignment = EdgeType::None;
    uint16_t groundEquivalent = 0;
    bool isOptional = false;
    uint32_t primaryTemplateId = 0;
  };

  BrushRegistry() noexcept;
  ~BrushRegistry() noexcept = default;

  // Non-copyable
  BrushRegistry(const BrushRegistry &) = delete;
  BrushRegistry &operator=(const BrushRegistry &) = delete;

  std::mt19937 &getRng() noexcept { return rng_; }

  // ========== Brush Management ==========

  /**
   * Add a brush to the registry (takes ownership).
   */
  void addBrush(std::unique_ptr<IBrush> brush);
  void registerExternalBrush(IBrush *brush);

  /**
   * Get a brush by name. Returns nullptr if not found.
   */
  IBrush *getBrush(const std::string &name) const;

  /**
   * Get or create a RAW brush for an item ID.
   * RAW brushes are created on-demand and cached.
   */
  IBrush *getOrCreateRAWBrush(uint16_t itemId);

  void setClientDataService(Services::ClientDataService *clientData);
  Services::ClientDataService *getClientDataService() const {
    return clientData_;
  }

  void registerItemBinding(uint16_t itemId, IBrush *brush);
  void unregisterItemBinding(uint16_t itemId, IBrush *brush);
  void registerDuplicateBrushAlias(const std::string &baseName,
                                   const std::string &aliasName);
  [[nodiscard]] std::vector<std::string>
  getDuplicateBrushAliases(const std::string &baseName) const;
  void registerCreatureBinding(const std::string &creatureName, IBrush *brush);
  void registerCreatureBinding(const std::string &creatureName, IBrush *brush,
                               bool isNpc);
  IBrush *getBrushForItem(uint16_t itemId) const;
  std::vector<IBrush *> getBrushesForItem(uint16_t itemId) const;
  [[nodiscard]] std::span<IBrush *const>
  getRegisteredBrushesForItem(uint16_t itemId) const noexcept;
  IBrush *getBrushForCreature(const std::string &creatureName) const;
  IBrush *getBrushForCreature(const std::string &creatureName,
                              bool isNpc) const;
  IBrush *getOrCreatePlaceholderBrush(const std::string &name);
  IBrush *resolveBrushForTile(const Domain::Tile &tile,
                              bool includeHouse = true) const;
  BrushId getBrushId(const IBrush *brush) const;
  IBrush *getBrushById(BrushId brushId) const;

  std::unique_ptr<Domain::Item>
  createItem(uint16_t itemId,
             std::optional<uint16_t> subtype = std::nullopt) const;

  void registerBorderTemplate(uint32_t id, BorderBlock border);
  void registerWallHateMeItem(uint16_t itemId);
  [[nodiscard]] bool isWallHateMeItem(uint16_t itemId) const noexcept;
  [[nodiscard]] bool isRegisteredBorderItem(uint16_t itemId) const;
  [[nodiscard]] bool isOptionalBorderItem(uint16_t itemId) const;
  void registerBorderBlockMetadata(const BorderBlock &border);
  void registerBorderItemMetadata(uint16_t itemId,
                                  BorderItemMetadata metadata);
  const BorderBlock *getBorderTemplate(uint32_t id) const;
  [[nodiscard]] BorderBrush *getBorderBrush(uint32_t borderId) const noexcept;
  [[nodiscard]] std::vector<GroundBrush *>
  getGroundBrushesUsingBorder(uint32_t borderId,
                              uint16_t fallbackServerId = 0) const;
  const BorderItemMetadata *getBorderItemMetadata(uint16_t itemId) const;
  void bindGroundEquivalentIds(Domain::ItemDefinitionStore &store) const;

  /**
   * Clear all brushes from the registry (including external brushes).
   */
  void clear();

  /**
   * Clear loaded XML/material brushes and bindings while preserving externally
   * owned built-in brushes registered by BrushController.
   */
  void clearMaterials();

  [[nodiscard]] uint64_t getMutationEpoch() const noexcept {
    return brush_mutation_epoch_;
  }

  [[nodiscard]] uint64_t getNamedBrushEpoch() const noexcept {
    return named_brush_epoch_;
  }

  [[nodiscard]] uint64_t getClearEpoch() const noexcept {
    return brush_clear_epoch_;
  }

  std::vector<IBrush *> getAllBrushes() const;
  [[nodiscard]] std::vector<IBrush *> getNamedBrushes() const;

private:
  static std::string normalizeKey(const std::string &value);
  void unregisterAllBindingsForBrush(IBrush *brush);
  void invalidateBorderItemCache(uint16_t itemId) noexcept {
    if (itemId < registered_border_cache_.size()) {
      registered_border_cache_[itemId] = 0u;
    }
  }

  // Brush ownership
  std::map<std::string, std::unique_ptr<IBrush>> named_brushes_;
  std::map<uint16_t, std::unique_ptr<IBrush>> raw_brushes_; // ItemID -> Brush
  std::map<std::string, std::unique_ptr<IBrush>> placeholder_brushes_;
  std::vector<IBrush *> external_brushes_;
  std::unordered_map<uint16_t, IBrush *> item_bindings_;
  std::unordered_map<uint16_t, std::vector<IBrush *>> item_bindings_all_;
  std::unordered_map<std::string, IBrush *> creature_bindings_;
  std::unordered_map<std::string, IBrush *> npc_creature_bindings_;
  std::unordered_map<uint32_t, BorderBlock> border_templates_;
  std::unordered_map<uint32_t, BorderBrush *> border_brushes_by_id_;
  std::unordered_map<uint16_t, BorderItemMetadata> border_item_metadata_;
  mutable std::vector<uint8_t> registered_border_cache_;
  std::unordered_set<uint16_t> wall_hate_me_items_;
  std::unordered_map<const IBrush *, BrushId> brush_ids_;
  std::unordered_map<BrushId, IBrush *> brushes_by_id_;
  std::unordered_map<std::string, BrushId> brush_ids_by_name_;
  std::unordered_map<std::string, std::vector<std::string>>
      duplicate_brush_aliases_;
  BrushId nextBrushId_ = 1;
  uint64_t brush_mutation_epoch_ = 1;
  uint64_t named_brush_epoch_ = 1;
  uint64_t brush_clear_epoch_ = 1;
  Services::ClientDataService *clientData_ = nullptr;
  std::mt19937 rng_;
};

} // namespace MapEditor::Brushes
