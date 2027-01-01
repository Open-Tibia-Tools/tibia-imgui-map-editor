#pragma once

#include "Brushes/Data/BorderBlock.h"
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor::Domain {
class ItemDefinitionStore;
}

namespace MapEditor::Brushes {

class BorderBrush;
class BrushRegistry;
class GroundBrush;
class IBrush;

/**
 * Owns border templates, per-item border metadata, wall-hate-me exclusions,
 * and a bitset index for fast border item queries.
 */
class BorderMetadataStore {
public:
  struct BorderItemMetadata {
    uint16_t group = 0;
    EdgeType alignment = EdgeType::None;
    uint16_t groundEquivalent = 0;
    // Deferred conflict tracking (RME PR #1188): XML registration runs before
    // ItemType::isGround() is known, so shared non-ground overlays like Banuta
    // corner 3189 in 7.60/8.00 receive different ground_equivalent values from
    // two brushes; warn only in bindBorderMetadataToStore() for ground items.
    uint16_t conflictingGroundEquivalent = 0;
    bool isOptional = false;
    uint32_t primaryTemplateId = 0;
  };

  BorderMetadataStore() noexcept = default;

  [[nodiscard]] std::unique_ptr<BorderBrush>
  registerTemplate(uint32_t id, BorderBlock border,
                   BrushRegistry &ownerRegistry);
  void registerBorderBrush(uint32_t borderId, BorderBrush *brush);
  void unregisterBorderBrush(const IBrush *brush) noexcept;

  void registerBlockMetadata(const BorderBlock &border);
  void registerItemMetadata(uint16_t itemId, BorderItemMetadata metadata);
  void registerWallHateMeItem(uint16_t itemId);

  [[nodiscard]] bool isWallHateMeItem(uint16_t itemId) const noexcept;
  [[nodiscard]] bool
  isRegisteredBorderItem(uint16_t itemId,
                         std::span<const IBrush *const> itemBrushes) const;
  [[nodiscard]] bool
  isOptionalBorderItem(uint16_t itemId,
                       std::span<const IBrush *const> itemBrushes) const;
  [[nodiscard]] bool hasAnyItemMetadataBit(uint16_t itemId) const noexcept {
    return hasMetadataBit(itemId);
  }
  [[nodiscard]] bool hasOptionalItemBit(uint16_t itemId) const noexcept {
    return (optional_item_bits_[itemId >> 6] &
            (uint64_t{1} << (itemId & 63u))) != 0u;
  }

  [[nodiscard]] const BorderBlock *getTemplate(uint32_t id) const;
  [[nodiscard]] BorderBrush *getBorderBrush(uint32_t borderId) noexcept;
  [[nodiscard]] const BorderBrush *
  getBorderBrush(uint32_t borderId) const noexcept;
  [[nodiscard]] const BorderItemMetadata *
  getItemMetadata(uint16_t itemId) const;
  [[nodiscard]] std::vector<GroundBrush *> getGroundBrushesUsingBorder(
      uint32_t borderId, uint16_t fallbackServerId,
      std::span<IBrush *const> candidates);
  [[nodiscard]] std::vector<const GroundBrush *> getGroundBrushesUsingBorder(
      uint32_t borderId, uint16_t fallbackServerId,
      std::span<const IBrush *const> candidates) const;

  void bindBorderMetadataToStore(Domain::ItemDefinitionStore &store) const;
  void clear() noexcept;

private:
  void markMetadataBit(uint16_t itemId) noexcept {
    metadata_item_bits_[itemId >> 6] |= (uint64_t{1} << (itemId & 63u));
  }
  void markOptionalBit(uint16_t itemId) noexcept {
    optional_item_bits_[itemId >> 6] |= (uint64_t{1} << (itemId & 63u));
  }
  [[nodiscard]] bool hasMetadataBit(uint16_t itemId) const noexcept {
    return (metadata_item_bits_[itemId >> 6] &
            (uint64_t{1} << (itemId & 63u))) != 0u;
  }

  std::unordered_map<uint32_t, BorderBlock> templates_;
  std::unordered_map<uint32_t, BorderBrush *> brushes_by_id_;
  std::unordered_map<uint16_t, BorderItemMetadata> item_metadata_;
  std::array<uint64_t, 1024> metadata_item_bits_{};
  std::array<uint64_t, 1024> optional_item_bits_{};
  std::unordered_set<uint16_t> wall_hate_me_items_;
};

} // namespace MapEditor::Brushes
