#pragma once

/**
 * @file PreviewInternalHelpers.h
 * @brief Shared ImGui-free, Rendering-free preview constants and pure helpers
 *        used by `Services/Preview/` providers/collectors and
 *        `Presentation/Overlays/PreviewOverlay`.
 */

#include "Brushes/Core/IBrush.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "PreviewTypes.h"
#include "Domain/IClientDataProvider.h"
#include <cstdint>
#include <optional>

namespace MapEditor::Services::Preview {

inline constexpr uint32_t kCtrlEraseFootprintColor = 0x55FF4444u;
inline constexpr uint32_t kEraserFootprintColor = 0x60FF4444u;
inline constexpr uint32_t kEraserSuperFootprintColor = 0x80FF2222u;
inline constexpr uint32_t kOptionalBorderColor = 0x80D7C45Au;

inline void appendAllBeforeItemsAsRemoved(PreviewTileData &previewTile,
                                          const Domain::Tile &beforeTile) {
  if (const auto *bg = beforeTile.getGround()) {
    const uint16_t bsub = static_cast<uint16_t>(bg->getSubtype());
    previewTile.addRemovedItem(bg->getServerId(), bsub, bsub);
  }
  for (const auto &item : beforeTile.getItems()) {
    if (item) {
      const uint16_t bsub = static_cast<uint16_t>(item->getSubtype());
      previewTile.addRemovedItem(item->getServerId(), bsub, bsub);
    }
  }
}

inline void copyCreatureToPreview(
    PreviewTileData &previewTile, const Domain::Creature *creature,
    PreviewItemRole role = PreviewItemRole::Primary) {
  if (!creature) {
    return;
  }
  previewTile.creature_name = creature->name;
  previewTile.creature_is_npc = creature->is_npc;
  previewTile.creature_role = role;
  if (creature->outfit.lookType > 0 || creature->outfit.lookItem > 0) {
    previewTile.creature_outfit = creature->outfit;
  }
  previewTile.creature_direction = static_cast<uint8_t>(creature->direction);
}

[[nodiscard]] inline bool altReplaceEquals(
    const ::MapEditor::Brushes::DrawContext::AltGroundReplaceState &a,
    const ::MapEditor::Brushes::DrawContext::AltGroundReplaceState &b) noexcept {
  return a.active == b.active && a.emptyOnly == b.emptyOnly &&
         a.replaceBrush == b.replaceBrush &&
         a.replaceRawGroundId == b.replaceRawGroundId;
}

[[nodiscard]] inline bool altReplaceEquals(
    const std::optional<
        ::MapEditor::Brushes::DrawContext::AltGroundReplaceState> &a,
    const std::optional<
        ::MapEditor::Brushes::DrawContext::AltGroundReplaceState> &b) noexcept {
  if (a.has_value() != b.has_value()) {
    return false;
  }
  if (!a.has_value()) {
    return true;
  }
  return altReplaceEquals(*a, *b);
}

[[nodiscard]] inline const Domain::ItemType *
resolveItemType(const Domain::Item *item,
                const Domain::IClientDataProvider *clientData) {
  if (!item) {
    return nullptr;
  }
  if (const auto *type = item->getType()) {
    return type;
  }
  return clientData ? clientData->getItemTypeByServerId(item->getServerId())
                    : nullptr;
}

/**
 * Classify an item's render layer for preview sorting and occlusion:
 *   0 = Ground
 *   1 = AlwaysOnBottom (non-OnTop)
 *   2 = Common / untyped
 *   3 = OnTop (checked before AlwaysOnBottom for dual-flagged items)
 */
[[nodiscard]] inline int
classifyItemRenderLayer(const Domain::ItemType *type) noexcept {
  if (!type) {
    return 2;
  }
  if (type->isGround()) {
    return 0;
  }
  if (type->isOnTop()) {
    return 3;
  }
  if (type->isOnBottom()) {
    return 1;
  }
  return 2;
}

} // namespace MapEditor::Services::Preview
