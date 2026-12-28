#include "Presentation/Overlays/PreviewOverlayTileRenderer.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/PreviewRenderTraversal.h"
#include "Presentation/Overlays/TileFlagOverlay.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Services/Preview/PreviewInternalHelpers.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace MapEditor::Presentation {

void PreviewOverlayTileRenderer::renderEntries(const EntryRenderContext &ctx) {
  for (const auto &entry : ctx.renderEntries) {
    const glm::vec2 screenPos =
        previewTileToScreen(entry.worldPos, ctx.viewFloor, ctx.cameraPos,
                            ctx.viewportPos, ctx.viewportSize, ctx.zoom);
    if (!isPreviewInViewport(screenPos, ctx.viewportPos, ctx.viewportSize,
                             ctx.tileSizePx * 3.0f)) {
      continue;
    }
    if (entry.isOccluder) {
      const auto &occ = ctx.occlusionScratch->occluders[entry.index];
      renderOccluderTile(ctx, *occ.tile, occ.worldPos);
    } else {
      const auto &tile = ctx.tiles[entry.index];
      const ImU32 tileTint = resolvePreviewTileTintU32(tile, ctx.baseTint);
      renderTileSprites(ctx, tile, entry.worldPos, tileTint);
    }
  }
}

void PreviewOverlayTileRenderer::renderTileSprites(
    const EntryRenderContext &ctx,
    const Services::Preview::PreviewTileData &tile,
    const Domain::Position &worldPos, ImU32 tintColor) {
  float accumulatedElevation = 0.0f;
  float zeroElevation = 0.0f;
  const float maxElev = Config::Rendering::MAX_TILE_ELEVATION * ctx.zoom;
  auto &types = multi_cell_scratch_.tileItemTypes;
  Rendering::ResolvedTileHooks previewHooks;
  resolvePreviewTileItemsAndHooks(tile, ctx.clientData, types, previewHooks);
  const bool replaceMapHooks = tile.replace_map_hooks;

  walkPreviewTileLayers(
      tile, types,
      [&](size_t i, bool applyElev) {
        float &elevRef = applyElev ? accumulatedElevation : zeroElevation;
        renderItem(ctx, tile.items[i], worldPos, elevRef, tintColor, applyElev,
                   false, previewHooks.hook_south, previewHooks.hook_east,
                   replaceMapHooks, types[i]);
      },
      [&]() {
        if (const Domain::Outfit *outfit =
                resolvePreviewCreatureOutfit(tile, ctx.clientData)) {
          glm::vec2 screenPos =
              previewTileToScreen(worldPos, ctx.viewFloor, ctx.cameraPos,
                                  ctx.viewportPos, ctx.viewportSize, ctx.zoom);
          const float clampedElev =
              (tile.items.empty() && !tile.replace_map_hooks && ctx.map)
                  ? Services::Preview::computeMapTileElevationPx(
                        ctx.map, worldPos, ctx.clientData, ctx.technicalItems) *
                        ctx.zoom
                  : std::min(accumulatedElevation, maxElev);
          screenPos.x -= clampedElev;
          screenPos.y -= clampedElev;
          outfit_renderer_.render(Rendering::OutfitRenderParams{
              .draw_list = ctx.drawList,
              .outfit = outfit,
              .client_data = ctx.clientData,
              .sprite_manager = ctx.spriteManager,
              .overlay_cache = ctx.spriteCache,
              .screen_pos = screenPos,
              .zoom = ctx.zoom,
              .direction = tile.creature_direction,
              .animation_frame = 0,
              .tint = tintColor,
              .animate_creatures =
                  ctx.animateCreatures && ctx.animTicks != nullptr,
              .creature_elapsed_ms =
                  ctx.animTicks ? ctx.animTicks->creature_ms : 0,
              .animate_items = ctx.animateItems && ctx.animTicks != nullptr,
              .item_elapsed_ms = ctx.animTicks ? ctx.animTicks->global_ms : 0,
              .world_pos = worldPos,
              .fluid_mapping =
                  resolvePreviewFluidMapping(ctx.map, ctx.clientData),
          });
        }
      });
}

void PreviewOverlayTileRenderer::renderOccluderTile(
    const EntryRenderContext &ctx, const Domain::Tile &tile,
    const Domain::Position &worldPos) {
  const float maxElev = Config::Rendering::MAX_TILE_ELEVATION * ctx.zoom;
  float accumulatedElevation = 0.0f;

  forEachOccluderTileItem(
      tile, ctx.clientData,
      [&](const Domain::Item *item, const Domain::ItemType *type,
          bool applyElev) {
        if (!isPreviewDrawableOccluderItem(type, ctx.clientData,
                                           ctx.technicalItems)) {
          return;
        }
        const int32_t elevPx =
            applyElev
                ? static_cast<int32_t>(
                      std::lround(accumulatedElevation / ctx.zoom))
                : 0;
        if (Services::Preview::itemOverlapsCoveredCells(
                *type, worldPos, elevPx, *ctx.occlusionScratch)) {
          const auto pItem = makePreviewItemFromDomain(*item);
          renderItem(ctx, pItem, worldPos, accumulatedElevation, IM_COL32_WHITE,
                     applyElev, true, false, false, false, type);
        } else if (applyElev && type->elevationPixels() > 0u) {
          accumulatedElevation = std::min(
              maxElev, accumulatedElevation +
                           static_cast<float>(type->elevationPixels()) * ctx.zoom);
        }
      });
}

void PreviewOverlayTileRenderer::renderItem(
    const EntryRenderContext &ctx,
    const Services::Preview::PreviewItemData &item,
    const Domain::Position &worldPos, float &accumulatedElevation,
    ImU32 tintColor, bool applyElevation, bool clipToCoveredCells,
    bool previewHookSouth, bool previewHookEast, bool replaceMapHooks,
    const Domain::ItemType *preResolvedType) {
  if (item.itemId == 0) {
    return;
  }
  const auto *itemType =
      preResolvedType ? preResolvedType
                      : ctx.clientData->getItemTypeByServerId(item.itemId);
  if (!itemType) {
    return;
  }

  const float tileSizePx = Config::Rendering::TILE_SIZE * ctx.zoom;
  const auto techIndicator = UI::Utils::resolveItemIndicator(
      itemType, ctx.clientData, ctx.technicalItems);
  if (techIndicator != Core::TileIndicatorType::None) {
    const glm::vec2 screenPos =
        previewTileToScreen(worldPos, ctx.viewFloor, ctx.cameraPos,
                            ctx.viewportPos, ctx.viewportSize, ctx.zoom);
    const bool isInvalidTint = (tintColor == kPreviewInvalidTileTint);
    UI::drawMapTileIndicator(
        ctx.drawList, techIndicator, ImVec2(screenPos.x, screenPos.y),
        ImVec2(screenPos.x + tileSizePx, screenPos.y + tileSizePx),
        isInvalidTint ? 0.45f : 0.60f);
    return;
  }
  if (itemType->sprite_ids.empty()) {
    return;
  }
  const float maxElev = Config::Rendering::MAX_TILE_ELEVATION * ctx.zoom;
  const float elevOffset =
      applyElevation
          ? std::min(accumulatedElevation + item.elevationOffset * ctx.zoom,
                     maxElev)
          : 0.0f;

  const auto layout = resolvePreviewItemPatternLayout(
      item, *itemType, worldPos, ctx.map, ctx.clientData, ctx.animTicks,
      ctx.animateItems, previewHookSouth, previewHookEast, replaceMapHooks);

  const glm::vec2 screenPos =
      previewTileToScreen(worldPos, ctx.viewFloor, ctx.cameraPos,
                          ctx.viewportPos, ctx.viewportSize, ctx.zoom);
  const float offsetX = static_cast<float>(itemType->draw_offset_x) * ctx.zoom;
  const float offsetY = static_cast<float>(itemType->draw_offset_y) * ctx.zoom;
  const float seX = screenPos.x + tileSizePx - offsetX - elevOffset;
  const float seY = screenPos.y + tileSizePx - offsetY - elevOffset;
  const float clipEps = computeCoveredCellClipEpsilonScreenPx(tileSizePx);

  layoutPreviewMultiCellItem(
      *itemType, layout, seX, seY, ctx.zoom, multi_cell_scratch_,
      [&](uint32_t sid, int &outW, int &outH) -> Rendering::Texture * {
        auto &tex = ctx.spriteCache->getTextureOrPlaceholder(sid);
        outW = static_cast<int>(tex.getWidth());
        outH = static_cast<int>(tex.getHeight());
        return &tex;
      },
      [&](Rendering::Texture *tex, float cellSeX, float cellSeY) {
        const float w = static_cast<float>(tex->getWidth()) * ctx.zoom;
        const float h = static_cast<float>(tex->getHeight()) * ctx.zoom;
        const float drawX = std::floor(cellSeX - w);
        const float drawY = std::floor(cellSeY - h);
        const float snappedW = std::max(1.0f, std::floor(cellSeX) - drawX);
        const float snappedH = std::max(1.0f, std::floor(cellSeY) - drawY);
        const auto texId =
            static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id()));
        if (clipToCoveredCells) {
          forEachCoveredCellClip(
              drawX, drawY, snappedW, snappedH, screenPos, tileSizePx, clipEps,
              true, worldPos, *ctx.occlusionScratch,
              [&](float rx0, float ry0, float rx1, float ry1, float fu0,
                  float fv0, float fu1, float fv1) {
                ctx.drawList->AddImage(texId, ImVec2(rx0, ry0),
                                       ImVec2(rx1, ry1), ImVec2(fu0, fv0),
                                       ImVec2(fu1, fv1), tintColor);
              });
        } else {
          ctx.drawList->AddImage(texId, ImVec2(drawX, drawY),
                                 ImVec2(drawX + snappedW, drawY + snappedH),
                                 ImVec2(0, 0), ImVec2(1, 1), tintColor);
        }
      });

  if (applyElevation && itemType->elevationPixels() > 0u) {
    accumulatedElevation = std::min(
        maxElev, accumulatedElevation +
                     static_cast<float>(itemType->elevationPixels()) * ctx.zoom);
  }
}

void PreviewOverlayTileRenderer::renderTileOverlays(
    ImDrawList *drawList, const Services::Preview::PreviewTileData &tile,
    const Domain::Position &worldPos, int currentFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom, bool showSpecialTiles) const {
  const float tileSizePx = Config::Rendering::TILE_SIZE * zoom;

  if (tile.has_spawn) {
    const glm::vec2 screenPos = previewTileToScreen(
        worldPos, currentFloor, cameraPos, viewportPos, viewportSize, zoom);
    const ImU32 validBorder = tile.spawn_is_npc
                                  ? Config::Colors::NPC_SPAWN_RADIUS_BORDER
                                  : Config::Colors::SPAWN_RADIUS_BORDER;
    const ImU32 spawnBorder =
        tile.is_invalid ? IM_COL32(255, 64, 64, 220) : validBorder;
    const int radius = tile.spawn_radius;
    if (radius >= 0) {
      const float spawnWidth = (radius * 2 + 1) * tileSizePx;
      const float topLeftX = screenPos.x - (radius * tileSizePx);
      const float topLeftY = screenPos.y - (radius * tileSizePx);
      if (tile.is_invalid) {
        drawList->AddRectFilled(
            ImVec2(topLeftX, topLeftY),
            ImVec2(topLeftX + spawnWidth, topLeftY + spawnWidth),
            IM_COL32(255, 48, 48, 64));
      }
      drawList->AddRect(ImVec2(topLeftX, topLeftY),
                        ImVec2(topLeftX + spawnWidth, topLeftY + spawnWidth),
                        spawnBorder, 0.0f, 0, 2.0f);
    }
    const ImVec2 centerTl(screenPos.x, screenPos.y);
    const ImVec2 centerBr(screenPos.x + tileSizePx, screenPos.y + tileSizePx);
    if (tile.is_invalid) {
      drawList->AddRectFilled(centerTl, centerBr, IM_COL32(255, 48, 48, 110));
    }
    const Core::TileIndicatorType indType =
        tile.spawn_is_npc ? Core::TileIndicatorType::NpcSpawn
                          : Core::TileIndicatorType::Spawn;
    UI::drawMapTileIndicator(drawList, indType, centerTl, centerBr,
                             tile.is_invalid ? 0.45f : 0.9f);
  }

  if (tile.indicator_type != Core::TileIndicatorType::None) {
    const glm::vec2 screenPos = previewTileToScreen(
        worldPos, currentFloor, cameraPos, viewportPos, viewportSize, zoom);
    const ImVec2 tl(screenPos.x, screenPos.y);
    const ImVec2 br(screenPos.x + tileSizePx, screenPos.y + tileSizePx);
    if (tile.is_invalid) {
      drawList->AddRectFilled(tl, br, IM_COL32(255, 48, 48, 110));
      drawList->AddRect(tl, br, IM_COL32(255, 64, 64, 220), 0.0f, 0, 1.5f);
    }
    UI::drawMapTileIndicator(drawList, tile.indicator_type, tl, br,
                             tile.is_invalid ? 0.45f : 0.9f);
  }
  if (showSpecialTiles && tile.preview_flags != Domain::TileFlag::None) {
    const glm::vec2 screenPos = previewTileToScreen(
        worldPos, currentFloor, cameraPos, viewportPos, viewportSize, zoom);
    Rendering::TileFlagOverlay::drawTileFlagsWash(
        drawList, ImVec2(screenPos.x, screenPos.y),
        ImVec2(screenPos.x + tileSizePx, screenPos.y + tileSizePx),
        tile.preview_flags);
  }
  if (tile.is_floor_below_punch) {
    const glm::vec2 screenPos = previewTileToScreen(
        worldPos, currentFloor, cameraPos, viewportPos, viewportSize, zoom);
    const ImVec2 tl(screenPos.x + 1.0f, screenPos.y + 1.0f);
    const ImVec2 br(screenPos.x + tileSizePx - 1.0f,
                    screenPos.y + tileSizePx - 1.0f);
    drawList->AddRectFilled(tl, br, IM_COL32(0, 210, 235, 55));
    drawList->AddRect(tl, br, IM_COL32(0, 225, 245, 220), 0.0f, 0, 2.0f);
    drawList->AddLine(tl, br, IM_COL32(0, 225, 245, 140), 1.0f);
  }
}

void PreviewOverlayTileRenderer::drawEdgeSegments(
    ImDrawList *drawList, std::span<const PreviewEdgeSegment> edges,
    const Domain::Position &anchorWorldPos, int viewFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom, bool useZoneColor,
    ImU32 fallbackColor, float thickness) const {
  const float vpMaxX = viewportPos.x + viewportSize.x;
  const float vpMaxY = viewportPos.y + viewportSize.y;
  for (const auto &e : edges) {
    const int16_t wz = static_cast<int16_t>(anchorWorldPos.z + e.z);
    if (wz < Config::Map::MIN_FLOOR || wz > Config::Map::MAX_FLOOR) {
      continue;
    }
    const glm::vec2 p0 = previewTileToScreen(
        {anchorWorldPos.x + e.x0, anchorWorldPos.y + e.y0, wz}, viewFloor,
        cameraPos, viewportPos, viewportSize, zoom);
    const glm::vec2 p1 = previewTileToScreen(
        {anchorWorldPos.x + e.x1, anchorWorldPos.y + e.y1, wz}, viewFloor,
        cameraPos, viewportPos, viewportSize, zoom);
    if (std::max(p0.x, p1.x) < viewportPos.x ||
        std::min(p0.x, p1.x) > vpMaxX ||
        std::max(p0.y, p1.y) < viewportPos.y ||
        std::min(p0.y, p1.y) > vpMaxY) {
      continue;
    }
    ImU32 lineCol = fallbackColor;
    if (useZoneColor) {
      lineCol = e.is_invalid
                    ? IM_COL32(255, 64, 64, 220)
                    : IM_COL32((e.zone_color >> 16) & 0xFFu,
                               (e.zone_color >> 8) & 0xFFu,
                               e.zone_color & 0xFFu, 220);
    } else if (e.is_invalid) {
      lineCol = kPreviewInvalidTileTint;
    }
    drawList->AddLine(ImVec2(p0.x, p0.y), ImVec2(p1.x, p1.y), lineCol,
                      thickness);
  }
}

void PreviewOverlayTileRenderer::renderEraseMaskPass(
    ImDrawList *drawList, std::span<const PreviewEraseSpan> eraseSpans,
    const Domain::Position &anchorWorldPos, int viewFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom, float tileSizePx) const {
  if (eraseSpans.empty()) {
    return;
  }
  const float vpMaxX = viewportPos.x + viewportSize.x;
  const float vpMaxY = viewportPos.y + viewportSize.y;
  const ImU32 maskColor = static_cast<ImU32>(Config::Colors::MAP_BACKGROUND);
  for (const auto &span : eraseSpans) {
    const int16_t wz = static_cast<int16_t>(anchorWorldPos.z + span.z);
    if (wz < Config::Map::MIN_FLOOR || wz > Config::Map::MAX_FLOOR) {
      continue;
    }
    const glm::vec2 p0 = previewTileToScreen(
        {anchorWorldPos.x + span.x0, anchorWorldPos.y + span.y, wz}, viewFloor,
        cameraPos, viewportPos, viewportSize, zoom);
    const float spanW = static_cast<float>(span.x1 - span.x0 + 1) * tileSizePx;
    const float vx0 = std::max(p0.x, viewportPos.x);
    const float vy0 = std::max(p0.y, viewportPos.y);
    const float vx1 = std::min(p0.x + spanW, vpMaxX);
    const float vy1 = std::min(p0.y + tileSizePx, vpMaxY);
    if (vx1 <= vx0 || vy1 <= vy0) {
      continue;
    }
    drawList->AddRectFilled(ImVec2(vx0, vy0), ImVec2(vx1, vy1), maskColor);
  }
}

void PreviewOverlayTileRenderer::renderZoneAndOverlayPasses(
    const ZoneOverlayContext &ctx) const {
  const float vpMaxX = ctx.viewportPos.x + ctx.viewportSize.x;
  const float vpMaxY = ctx.viewportPos.y + ctx.viewportSize.y;
  const float outlineThickness = std::max(1.0f, ctx.zoom * 1.5f);

  // Pass 2a: Precomputed merged horizontal zone wash spans.
  for (const auto &span : ctx.zoneSpans) {
    const int16_t wz = static_cast<int16_t>(ctx.anchorWorldPos.z + span.z);
    if (wz < Config::Map::MIN_FLOOR || wz > Config::Map::MAX_FLOOR) {
      continue;
    }
    const glm::vec2 p0 = previewTileToScreen(
        {ctx.anchorWorldPos.x + span.x0, ctx.anchorWorldPos.y + span.y, wz},
        ctx.viewFloor, ctx.cameraPos, ctx.viewportPos, ctx.viewportSize,
        ctx.zoom);
    const float spanW =
        static_cast<float>(span.x1 - span.x0 + 1) * ctx.tileSizePx;
    const float vx0 = std::max(p0.x, ctx.viewportPos.x);
    const float vy0 = std::max(p0.y, ctx.viewportPos.y);
    const float vx1 = std::min(p0.x + spanW, vpMaxX);
    const float vy1 = std::min(p0.y + ctx.tileSizePx, vpMaxY);
    if (vx1 <= vx0 || vy1 <= vy0) {
      continue;
    }
    ImU32 fillCol = IM_COL32(255, 48, 48, 110);
    if (!span.is_invalid) {
      const uint32_t rawA = (span.zone_color >> 24) & 0xFFu;
      const uint32_t a =
          ctx.skipSpritesForLod ? std::max<uint32_t>(rawA, 0x4Cu) : rawA;
      fillCol = IM_COL32((span.zone_color >> 16) & 0xFFu,
                         (span.zone_color >> 8) & 0xFFu,
                         span.zone_color & 0xFFu, a);
    }
    ctx.drawList->AddRectFilled(ImVec2(vx0, vy0), ImVec2(vx1, vy1), fillCol);
  }

  // Pass 2b: Special tile overlays only (spawns, indicators, flags, punch holes).
  for (const size_t tileIdx : ctx.specialOverlayIndices) {
    const auto &tile = ctx.tiles[tileIdx];
    const Domain::Position worldPos{
        ctx.anchorWorldPos.x + tile.relativePosition.x,
        ctx.anchorWorldPos.y + tile.relativePosition.y,
        static_cast<int16_t>(ctx.anchorWorldPos.z + tile.relativePosition.z)};
    if (worldPos.z < Config::Map::MIN_FLOOR ||
        worldPos.z > Config::Map::MAX_FLOOR) {
      continue;
    }
    const glm::vec2 screenPos =
        previewTileToScreen(worldPos, ctx.viewFloor, ctx.cameraPos,
                            ctx.viewportPos, ctx.viewportSize, ctx.zoom);
    const float cullMargin =
        tile.has_spawn
            ? ctx.tileSizePx *
                  static_cast<float>(std::max(tile.spawn_radius, 0) + 1)
            : ctx.tileSizePx * 3.0f;
    if (!isPreviewInViewport(screenPos, ctx.viewportPos, ctx.viewportSize,
                             cullMargin)) {
      continue;
    }
    renderTileOverlays(ctx.drawList, tile, worldPos, ctx.viewFloor,
                       ctx.cameraPos, ctx.viewportPos, ctx.viewportSize,
                       ctx.zoom, ctx.showSpecialTiles);
  }

  // Pass 2c: Precomputed zone & footprint perimeter edge segments.
  drawEdgeSegments(ctx.drawList, ctx.zoneEdges, ctx.anchorWorldPos,
                   ctx.viewFloor, ctx.cameraPos, ctx.viewportPos,
                   ctx.viewportSize, ctx.zoom, true, 0u, 1.5f);
  drawEdgeSegments(ctx.drawList, ctx.outlineEdges, ctx.anchorWorldPos,
                   ctx.viewFloor, ctx.cameraPos, ctx.viewportPos,
                   ctx.viewportSize, ctx.zoom, false, ctx.tintColor,
                   outlineThickness);
}

} // namespace MapEditor::Presentation
