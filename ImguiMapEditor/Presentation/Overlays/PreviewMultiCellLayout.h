#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Services/ClientDataService.h"
#include "Utils/PatternCalculator.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Presentation {

/**
 * Reusable per-renderer scratch buffers for multi-cell sprite resolution and
 * per-tile item type lookup, avoiding per-frame heap allocations.
 */
template <typename SlotT> struct PreviewMultiCellScratch {
  std::vector<SlotT> slots;
  std::vector<int> colWidths;
  std::vector<int> rowHeights;
  std::vector<const Domain::ItemType *> tileItemTypes;
};

[[nodiscard]] inline Domain::FluidMapping resolvePreviewFluidMapping(
    const Domain::ChunkedMap *map,
    const Services::ClientDataService *clientData) noexcept {
  if (map) {
    return map->getFormatProfile().fluid_mapping;
  }
  if (clientData) {
    if (const auto detected = clientData->getDetectedFluidMapping();
        detected.has_value()) {
      return *detected;
    }
    switch (Domain::inferServerFamily(clientData->getDataSource())) {
    case Domain::ServerFamily::Canary:
      return Domain::FluidMapping::Canary;
    case Domain::ServerFamily::Srv:
      return Domain::FluidMapping::Srv;
    case Domain::ServerFamily::Tfs:
      return Domain::FluidMapping::Tfs;
    }
  }
  return Domain::FluidMapping::Tfs;
}

[[nodiscard]] inline PreviewItemPatternLayout resolvePreviewItemPatternLayout(
    const Services::Preview::PreviewItemData &item,
    const Domain::ItemType &itemType, const Domain::Position &worldPos,
    const Domain::ChunkedMap *map, Services::ClientDataService *clientData,
    const Rendering::AnimationTicks *animTicks, bool animateItems,
    bool previewHookSouth, bool previewHookEast, uint8_t previewWallFallback,
    bool replaceMapHooks) {
  PreviewItemPatternLayout layout;
  layout.width = std::max(1, static_cast<int>(itemType.width));
  layout.height = std::max(1, static_cast<int>(itemType.height));
  layout.layers = std::max(1, static_cast<int>(itemType.layers));
  const int patX = std::max(1, static_cast<int>(itemType.pattern_x));
  const int patY = std::max(1, static_cast<int>(itemType.pattern_y));
  const int patZ = std::max(1, static_cast<int>(itemType.pattern_z));
  const int frames = std::max(1, static_cast<int>(itemType.frames));

  Utils::MapPatternContext pctx;
  pctx.tile_x = worldPos.x;
  pctx.tile_y = worldPos.y;
  pctx.tile_z = worldPos.z;
  pctx.has_subtype = true;
  pctx.fluid_mapping = resolvePreviewFluidMapping(map, clientData);
  if (item.explicit_subtype.has_value()) {
    pctx.subtype = *item.explicit_subtype;
  } else if (itemType.isFluidContainer()) {
    pctx.subtype = Domain::LIQUID_NONE;
  } else {
    pctx.subtype = static_cast<uint16_t>(item.subtype);
  }

  if (itemType.isHangable()) {
    Rendering::ResolvedTileHooks hooks;
    hooks.hook_south = itemType.hookSouth() || previewHookSouth;
    hooks.hook_east = itemType.hookEast() || previewHookEast;
    hooks.wall_hook_fallback = previewWallFallback;
    if (!replaceMapHooks && map) {
      if (const auto *mapTile = map->getTile(worldPos)) {
        auto acc = [&](const Domain::Item *ti) {
          if (!ti) {
            return;
          }
          const auto *t =
              ti->getType()
                  ? ti->getType()
                  : clientData->getItemTypeByServerId(ti->getServerId());
          hooks.accumulate(t, ti->getServerId(), clientData);
        };
        if (mapTile->hasGround()) {
          acc(mapTile->getGround());
        }
        for (const auto &ti : mapTile->getItems()) {
          acc(ti.get());
        }
      }
    }
    pctx.hook_south = hooks.hook_south;
    pctx.hook_east = hooks.hook_east;
    pctx.fallback_wall_pattern = hooks.wall_hook_fallback;
  }

  const auto pat = Utils::calculateMapPattern(itemType, pctx);
  const int frame =
      (animateItems && animTicks && frames > 1)
          ? Rendering::ItemAnimation::getPhase(itemType, animTicks->global_ms,
                                               worldPos.x, worldPos.y,
                                               worldPos.z)
          : 0;
  layout.patternOffset = static_cast<size_t>(
      ((((frame % frames) * patZ + pat.z) * patY + pat.y) * patX + pat.x) *
      layout.layers);
  return layout;
}

/**
 * Shared multi-cell item sprite resolution and SE-anchored layout traversal
 * used by both PreviewOverlayAtlasRenderer and PreviewOverlayTileRenderer.
 */
template <typename SlotT, typename ResolveFn, typename EmitFn>
inline void layoutPreviewMultiCellItem(
    const Domain::ItemType &itemType, const PreviewItemPatternLayout &layout,
    float seX, float seY, float cellStepScale,
    PreviewMultiCellScratch<SlotT> &scratch, ResolveFn &&resolveFn,
    EmitFn &&emitFn) {
  if (itemType.sprite_ids.empty()) {
    return;
  }
  const int width = layout.width;
  const int height = layout.height;
  const int layers = layout.layers;
  const size_t patternOffset = layout.patternOffset;
  const size_t total = static_cast<size_t>(width) *
                       static_cast<size_t>(height) *
                       static_cast<size_t>(layers);

  scratch.slots.assign(total, nullptr);
  scratch.colWidths.assign(static_cast<size_t>(width), 32);
  scratch.rowHeights.assign(static_cast<size_t>(height), 32);

  for (int cy = 0; cy < height; ++cy) {
    for (int cx = 0; cx < width; ++cx) {
      for (int layer = 0; layer < layers; ++layer) {
        size_t idx = ((patternOffset + layer) * height + cy) * width + cx;
        if (idx >= itemType.sprite_ids.size()) {
          idx %= itemType.sprite_ids.size();
        }
        const uint32_t sid = itemType.sprite_ids[idx];
        if (sid == 0) {
          continue;
        }
        int cellW = 0;
        int cellH = 0;
        SlotT resolved = resolveFn(sid, cellW, cellH);
        if (!resolved) {
          continue;
        }
        scratch.colWidths[static_cast<size_t>(cx)] =
            std::max(scratch.colWidths[static_cast<size_t>(cx)], cellW);
        scratch.rowHeights[static_cast<size_t>(cy)] =
            std::max(scratch.rowHeights[static_cast<size_t>(cy)], cellH);
        scratch.slots[(static_cast<size_t>(cy) * width + cx) * layers + layer] =
            resolved;
      }
    }
  }

  float yOff = 0.0f;
  for (int cy = 0; cy < height; ++cy) {
    const float cellSeY = seY - yOff;
    float xOff = 0.0f;
    for (int cx = 0; cx < width; ++cx) {
      const float cellSeX = seX - xOff;
      for (int layer = 0; layer < layers; ++layer) {
        if (SlotT slot =
                scratch.slots[(static_cast<size_t>(cy) * width + cx) * layers +
                              layer]) {
          emitFn(slot, cellSeX, cellSeY);
        }
      }
      xOff += static_cast<float>(scratch.colWidths[static_cast<size_t>(cx)]) *
              cellStepScale;
    }
    yOff += static_cast<float>(scratch.rowHeights[static_cast<size_t>(cy)]) *
            cellStepScale;
  }
}

} // namespace MapEditor::Presentation
