#pragma once

#include "Brushes/Data/BorderBlock.h"
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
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
 * and a non-mutable bitset index for fast border item queries.
 */
class BorderMetadataStore {
public:
  struct BorderItemMetadata {
    uint16_t group = 0;
    EdgeType alignment = EdgeType::None;
    uint16_t groundEquivalent = 0;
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
                         std::span<IBrush *const> itemBrushes) const;
  [[nodiscard]] bool
  isOptionalBorderItem(uint16_t itemId,
                       std::span<IBrush *const> itemBrushes) const;

  [[nodiscard]] const BorderBlock *getTemplate(uint32_t id) const;
  [[nodiscard]] BorderBrush *getBorderBrush(uint32_t borderId) const noexcept;
  [[nodiscard]] const BorderItemMetadata *
  getItemMetadata(uint16_t itemId) const;
  [[nodiscard]] std::vector<GroundBrush *> getGroundBrushesUsingBorder(
      uint32_t borderId, uint16_t fallbackServerId,
      const std::map<std::string, std::unique_ptr<IBrush>> &namedBrushes) const;

  void bindGroundEquivalentIds(Domain::ItemDefinitionStore &store) const;
  void clear() noexcept;

private:
  void markMetadataBit(uint16_t itemId) noexcept {
    metadata_item_bits_[itemId >> 6] |= (uint64_t{1} << (itemId & 63u));
  }
  [[nodiscard]] bool hasMetadataBit(uint16_t itemId) const noexcept {
    return (metadata_item_bits_[itemId >> 6] &
            (uint64_t{1} << (itemId & 63u))) != 0u;
  }

  std::unordered_map<uint32_t, BorderBlock> templates_;
  std::unordered_map<uint32_t, BorderBrush *> brushes_by_id_;
  std::unordered_map<uint16_t, BorderItemMetadata> item_metadata_;
  std::array<uint64_t, 1024> metadata_item_bits_{};
  std::unordered_set<uint16_t> wall_hate_me_items_;
};

} // namespace MapEditor::Brushes
