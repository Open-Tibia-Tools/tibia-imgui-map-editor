#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapEditor {

namespace Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
} // namespace Domain

namespace IO {
class ISpriteSource;
} // namespace IO

namespace Services {
class ClientDataService;
class TechnicalItemRegistry;
} // namespace Services

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace UI {

/**
 * Shared ImGui-free catalog cache wrapping AllItemsModel classification and
 * time-sliced sprite pixel checks (default 2.0 ms/frame).
 * Used by both AllItemsPaletteView and ReplaceLibraryPanel so empty placeholder
 * filtering and cache invalidation share a single source of truth.
 */
class AllItemsCatalogCache {
public:
  struct ItemEntry {
    uint16_t serverId = 0u;
    uint32_t clientId = 0u;
    bool hasDecay = false;
    bool isEmptyPlaceholder = false;
    bool needsSpriteCheck = false;
    const Domain::ItemType *type = nullptr;
    std::string displayName;
    std::string listDisplayName;
    std::string lowerName;
    std::string lowerSortName;
  };

  struct SourceContext {
    const Services::ClientDataService *clientData = nullptr;
    const Services::TechnicalItemRegistry *technicalItems = nullptr;
    const Brushes::BrushRegistry *brushRegistry = nullptr;
    bool populateDisplayMetadata = false;
  };

  void clear() noexcept;

  /**
   * Rebuilds the catalog when any cache key component changes:
   * (clientData, itemCount, spriteSource, technicalItems, techVersion,
   *  brushRegistry, namedBrushEpoch, populateDisplayMetadata).
   * Returns true if a rebuild occurred.
   */
  bool syncSourceIfNeeded(const SourceContext &ctx);

  /**
   * Processes queued sprite visibility checks up to budgetMs.
   * Returns true if at least one item was newly marked as an empty placeholder.
   */
  bool drainPendingSpriteChecks(IO::ISpriteSource *spriteSource,
                                double budgetMs = 2.0);

  [[nodiscard]] std::span<const ItemEntry> entries() const noexcept {
    return allItems_;
  }

  [[nodiscard]] std::span<const uint16_t>
  visibleItemIds(bool hideEmpty) const noexcept {
    return hideEmpty ? std::span<const uint16_t>(nonEmptyItemIds_)
                     : std::span<const uint16_t>(allItemIds_);
  }

  [[nodiscard]] size_t hiddenEmptyCount() const noexcept {
    return emptyPlaceholderCount_;
  }

  [[nodiscard]] size_t pendingSpriteCheckCount() const noexcept {
    return pendingSpriteChecks_.size() - pendingSpriteCheckCursor_;
  }

  [[nodiscard]] size_t spriteVisibleCacheSize() const noexcept {
    return spriteVisibleCache_.size();
  }

  [[nodiscard]] bool hasPendingSpriteChecks() const noexcept {
    return pendingSpriteCheckCursor_ < pendingSpriteChecks_.size();
  }

  [[nodiscard]] uint64_t sourceRebuildCount() const noexcept {
    return sourceRebuildCount_;
  }

  [[nodiscard]] const ItemEntry *findByServerId(uint16_t serverId) const noexcept;

protected:
  size_t emptyPlaceholderCount_ = 0u;
  uint64_t sourceRebuildCount_ = 0u;
  std::vector<ItemEntry> allItems_;
  std::vector<size_t> pendingSpriteChecks_;
  size_t pendingSpriteCheckCursor_ = 0u;
  std::unordered_map<uint32_t, bool> spriteVisibleCache_;

private:
  void rebuildVisibleIdBuffers();

  const Services::ClientDataService *cachedClientData_ = nullptr;
  size_t cachedItemCount_ = 0u;
  const IO::ISpriteSource *cachedSpriteSource_ = nullptr;
  const Services::TechnicalItemRegistry *cachedTechnicalItems_ = nullptr;
  uint64_t cachedTechnicalVersion_ = 0u;
  const Brushes::BrushRegistry *cachedBrushRegistry_ = nullptr;
  uint64_t cachedNamedEpoch_ = 0u;
  bool cachedPopulateDisplayMetadata_ = false;

  std::vector<uint16_t> allItemIds_;
  std::vector<uint16_t> nonEmptyItemIds_;
};

} // namespace UI
} // namespace MapEditor
