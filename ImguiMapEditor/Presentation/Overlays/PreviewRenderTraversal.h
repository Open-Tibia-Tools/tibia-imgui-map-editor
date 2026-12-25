#pragma once

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewInternalHelpers.h"
#include "Services/Preview/PreviewOcclusionCollector.h"
#include "Services/Preview/PreviewTypes.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <vector>

namespace MapEditor::Presentation {

[[nodiscard]] inline const Domain::ItemType *
resolvePreviewDomainItemType(const Domain::Item *item,
                             Services::ClientDataService *clientData) {
  if (!item) {
    return nullptr;
  }
  if (const auto *type = item->getType()) {
    return type;
  }
  return clientData ? clientData->getItemTypeByServerId(item->getServerId())
                    : nullptr;
}

[[nodiscard]] inline bool isPreviewDrawableOccluderItem(
    const Domain::ItemType *type, Services::ClientDataService *clientData,
    const Services::TechnicalItemRegistry *techItems) {
  return type && type->isValidForRendering() && !type->sprite_ids.empty() &&
         UI::Utils::resolveItemIndicator(type, clientData, techItems) ==
             Core::TileIndicatorType::None;
}

[[nodiscard]] inline Services::Preview::PreviewItemData
makePreviewItemFromDomain(const Domain::Item &item) noexcept {
  const uint16_t sub = static_cast<uint16_t>(item.getSubtype());
  return Services::Preview::PreviewItemData(item.getServerId(), sub, 0.0f, sub);
}

[[nodiscard]] inline const Domain::Outfit *
resolvePreviewCreatureOutfit(const Services::Preview::PreviewTileData &tile,
                             Services::ClientDataService *clientData) {
  if (!tile.creature_name.has_value()) {
    return nullptr;
  }
  if (tile.creature_outfit.has_value() &&
      (tile.creature_outfit->lookType > 0 ||
       tile.creature_outfit->lookItem > 0)) {
    return &*tile.creature_outfit;
  }
  if (!clientData) {
    return nullptr;
  }
  const Domain::CreatureType *creatureType = clientData->getCreatureType(
      *tile.creature_name, tile.creature_is_npc);
  if (creatureType && (creatureType->outfit.lookType > 0 ||
                       creatureType->outfit.lookItem > 0)) {
    return &creatureType->outfit;
  }
  return nullptr;
}

/**
 * Shared covered-cell clip epsilon in screen pixels for the CPU ImDrawList
 * preview renderer.
 */
[[nodiscard]] constexpr float
computeCoveredCellClipEpsilonScreenPx(float tileSizePx) noexcept {
  return std::min(0.5f, std::max(0.0f, tileSizePx) * 0.1f);
}

/**
 * Shared covered-cell clip epsilon converted to world pixels for the GPU
 * atlas-instanced renderer so (worldEps * zoom == screenEps) identically across
 * all zoom levels.
 */
[[nodiscard]] constexpr float
computeCoveredCellClipEpsilonWorldPx(float tileWorldSizePx,
                                     float zoom) noexcept {
  if (!(zoom > 0.0f)) {
    return 0.0f;
  }
  return computeCoveredCellClipEpsilonScreenPx(tileWorldSizePx * zoom) / zoom;
}

/**
 * Shared covered-cell rectangle clipper for SE occluders used by both the GPU
 * atlas-instanced renderer and the CPU ImDrawList fallback renderer.
 */
template <typename EmitClippedFn>
inline void forEachCoveredCellClip(
    float drawX, float drawY, float w, float h, const glm::vec2 &anchorPx,
    float cellSizePx, float eps, bool roundCellBounds,
    const Domain::Position &worldPos,
    const Services::Preview::PreviewOcclusionScratch &scratch,
    EmitClippedFn &&emitClipped) {
  if (w <= 0.0f || h <= 0.0f || cellSizePx <= 0.0f) {
    return;
  }
  const int32_t txMin =
      worldPos.x +
      static_cast<int32_t>(std::floor((drawX + eps - anchorPx.x) / cellSizePx));
  const int32_t txMax =
      worldPos.x +
      static_cast<int32_t>(
          std::floor((drawX + w - eps - anchorPx.x) / cellSizePx));
  const int32_t tyMin =
      worldPos.y +
      static_cast<int32_t>(std::floor((drawY + eps - anchorPx.y) / cellSizePx));
  const int32_t tyMax =
      worldPos.y +
      static_cast<int32_t>(
          std::floor((drawY + h - eps - anchorPx.y) / cellSizePx));
  if (txMax < txMin || tyMax < tyMin || (txMax - txMin) > 8 ||
      (tyMax - tyMin) > 8) {
    return;
  }

  for (int32_t ty = tyMin; ty <= tyMax; ++ty) {
    for (int32_t tx = txMin; tx <= txMax; ++tx) {
      if (!scratch.isCoveredCellOccludedBy(tx, ty, worldPos.z, worldPos.x,
                                           worldPos.y)) {
        continue;
      }
      float cx0 = anchorPx.x + static_cast<float>(tx - worldPos.x) * cellSizePx;
      float cy0 = anchorPx.y + static_cast<float>(ty - worldPos.y) * cellSizePx;
      float cx1 =
          anchorPx.x + static_cast<float>(tx + 1 - worldPos.x) * cellSizePx;
      float cy1 =
          anchorPx.y + static_cast<float>(ty + 1 - worldPos.y) * cellSizePx;
      if (roundCellBounds) {
        cx0 = std::round(cx0);
        cx1 = std::round(cx1);
        cy0 = std::round(cy0);
        cy1 = std::round(cy1);
      }
      const float rx0 = std::max(drawX, cx0);
      const float rx1 = std::min(drawX + w, cx1);
      const float ry0 = std::max(drawY, cy0);
      const float ry1 = std::min(drawY + h, cy1);
      if (rx1 <= rx0 || ry1 <= ry0) {
        continue;
      }
      emitClipped(rx0, ry0, rx1, ry1, (rx0 - drawX) / w, (ry0 - drawY) / h,
                  (rx1 - drawX) / w, (ry1 - drawY) / h);
    }
  }
}

/**
 * Shared layer-ordered occluder tile traversal: Ground (elev) -> Layers 1..2
 * (elev) -> Layer 3 OnTop (no elev).
 */
template <typename VisitFn>
inline void forEachOccluderTileItem(const Domain::Tile &tile,
                                    Services::ClientDataService *clientData,
                                    VisitFn &&visit) {
  if (const auto *ground = tile.getGround()) {
    if (const auto *type = resolvePreviewDomainItemType(ground, clientData)) {
      visit(ground, type, true);
    }
  }
  const auto &items = tile.getItems();
  for (int layer = 1; layer <= 2; ++layer) {
    for (const auto &item : items) {
      const auto *type = resolvePreviewDomainItemType(item.get(), clientData);
      if (type && Services::Preview::classifyItemRenderLayer(type) == layer) {
        visit(item.get(), type, true);
      }
    }
  }
  for (const auto &item : items) {
    const auto *type = resolvePreviewDomainItemType(item.get(), clientData);
    if (type && Services::Preview::classifyItemRenderLayer(type) == 3) {
      visit(item.get(), type, false);
    }
  }
}

inline void resolvePreviewTileItemsAndHooks(
    const Services::Preview::PreviewTileData &tile,
    Services::ClientDataService *clientData,
    std::vector<const Domain::ItemType *> &outTypes,
    Rendering::ResolvedTileHooks &outHooks) {
  const size_t n = tile.items.size();
  outTypes.assign(n, nullptr);
  for (size_t i = 0; i < n; ++i) {
    const auto &it = tile.items[i];
    const auto *type = (clientData && it.itemId != 0)
                           ? clientData->getItemTypeByServerId(it.itemId)
                           : nullptr;
    outTypes[i] = type;
    outHooks.accumulate(type, it.itemId, clientData);
  }
}

/**
 * Shared preview tile layer walk: Ground(0) -> OnBottom(1) -> Common(2) ->
 * Creature -> OnTop(3, zero elevation).
 */
template <typename EmitItemFn, typename EmitCreatureFn>
inline void walkPreviewTileLayers(
    const Services::Preview::PreviewTileData &tile,
    std::span<const Domain::ItemType *const> types, EmitItemFn &&emitItem,
    EmitCreatureFn &&emitCreature) {
  const size_t n = types.size();
  for (int layer = 0; layer <= 2; ++layer) {
    for (size_t i = 0; i < n; ++i) {
      if (Services::Preview::classifyItemRenderLayer(types[i]) == layer) {
        emitItem(i, true);
      }
    }
  }
  if (tile.creature_name.has_value()) {
    emitCreature();
  }
  for (size_t i = 0; i < n; ++i) {
    if (Services::Preview::classifyItemRenderLayer(types[i]) == 3) {
      emitItem(i, false);
    }
  }
}

} // namespace MapEditor::Presentation
