#include "Presentation/Overlays/PreviewOverlayTileRenderer.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "Presentation/Overlays/PreviewRenderTraversal.h"
#include "Presentation/Overlays/TileFlagOverlay.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Services/Preview/PreviewInternalHelpers.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace MapEditor::Presentation {

namespace {

[[nodiscard]] ImU32 applyPulseAlpha(ImU32 col, float pulse_t, float base_alpha,
                                    float pulse_boost) noexcept {
  const uint32_t r = (col >> IM_COL32_R_SHIFT) & 0xFFu;
  const uint32_t g = (col >> IM_COL32_G_SHIFT) & 0xFFu;
  const uint32_t b = (col >> IM_COL32_B_SHIFT) & 0xFFu;
  const float a = std::clamp(base_alpha + pulse_boost * pulse_t, 0.0f, 1.0f);
  return IM_COL32(r, g, b, static_cast<uint32_t>(std::lround(a * 255.0f)));
}

void drawModernHaloRect(ImDrawList *drawList, const ImVec2 &tl,
                        const ImVec2 &br, ImU32 haloCol, ImU32 coreCol,
                        float haloW, float coreW) {
  if (haloCol != 0u && haloW > 0.0f) {
    drawList->AddRect(tl, br, haloCol, 0.0f, haloW, ImDrawFlags_None);
  }
  if (coreCol != 0u && coreW > 0.0f) {
    drawList->AddRect(tl, br, coreCol, 0.0f, coreW, ImDrawFlags_None);
  }
}

[[nodiscard]] ImU32 makeSemanticPerimeterCore(uint32_t zone_color_argb,
                                              float pulse_t) noexcept {
  const uint32_t r = (zone_color_argb >> 16) & 0xFFu;
  const uint32_t g = (zone_color_argb >> 8) & 0xFFu;
  const uint32_t b = zone_color_argb & 0xFFu;
  const uint32_t a = static_cast<uint32_t>(
      std::clamp(225.0f + 25.0f * pulse_t, 0.0f, 255.0f));
  return IM_COL32(r, g, b, a);
}

[[nodiscard]] OuterPerimeterDrawStyle
makeSolidPerimeterStyle(const HighlightOverlayVisuals &vis,
                        bool use_silhouette_widths) noexcept {
  return OuterPerimeterDrawStyle{
      .core_color = vis.outline_color,
      .halo_color = vis.halo_color,
      .core_width_px = use_silhouette_widths ? vis.core_width_px
                                             : vis.perimeter_core_width_px,
      .halo_width_px = use_silhouette_widths ? vis.halo_width_px
                                             : vis.perimeter_halo_width_px,
      .outset_px = 0.0f,
  };
}

void renderModernPerimeterEdges(
    const PreviewOverlayTileRenderer::ZoneOverlayContext &ctx,
    const Domain::ICoordinateTransformer &camera,
    const HighlightOverlayVisuals &modernVis,
    const HighlightOverlayVisuals &invalidVis,
    const HighlightOverlayVisuals &destructiveVis) {
  const int16_t activeFloor = static_cast<int16_t>(ctx.viewFloor);
  for (const auto &group : ctx.modernZoneGroups) {
    if (group.segments.empty()) {
      continue;
    }
    OuterPerimeterDrawStyle style{};
    if (group.isInvalid) {
      style = makeSolidPerimeterStyle(invalidVis, false);
    } else if (ctx.modernDestructiveAlert) {
      style = makeSolidPerimeterStyle(destructiveVis, false);
    } else {
      style = OuterPerimeterDrawStyle{
          .core_color = makeSemanticPerimeterCore(group.zoneColor,
                                                  modernVis.pulse_intensity),
          .halo_color = modernVis.halo_color,
          .core_width_px = modernVis.perimeter_core_width_px,
          .halo_width_px = modernVis.perimeter_halo_width_px,
          .outset_px = 0.0f,
      };
    }
    drawOutsetPerimeterSegments(ctx.drawList, camera, group.segments,
                                activeFloor, style);
  }

  if (ctx.modernPerimeterLod) {
    if (!ctx.modernLodPerimeter.empty()) {
      const auto &vis = ctx.modernDestructiveAlert ? destructiveVis : modernVis;
      const auto style = makeSolidPerimeterStyle(vis, true);
      drawOutsetPerimeterSegments(ctx.drawList, camera, ctx.modernLodPerimeter,
                                  activeFloor, style);
    }
    return;
  }

  if (!ctx.modernEraseFootprint.empty()) {
    const uint32_t haloA =
        (destructiveVis.halo_color >> IM_COL32_A_SHIFT) & 0xFFu;
    const ImU32 subtleHalo =
        (destructiveVis.halo_color & ~IM_COL32_A_MASK) |
        (static_cast<ImU32>(std::lround(static_cast<float>(haloA) * 0.55f))
         << IM_COL32_A_SHIFT);
    const OuterPerimeterDrawStyle eraseStyle{
        .core_color =
            applyPulseAlpha(destructiveVis.outline_color, 0.0f, 0.62f, 0.0f),
        .halo_color = subtleHalo,
        .core_width_px = destructiveVis.perimeter_core_width_px,
        .halo_width_px = destructiveVis.perimeter_halo_width_px,
        .outset_px = 0.0f,
    };
    drawOutsetPerimeterSegments(ctx.drawList, camera, ctx.modernEraseFootprint,
                                activeFloor, eraseStyle);
  }

  if (!ctx.modernValidOutline.empty()) {
    const auto style = makeSolidPerimeterStyle(modernVis, false);
    drawOutsetPerimeterSegments(ctx.drawList, camera, ctx.modernValidOutline,
                                activeFloor, style);
  }
  if (!ctx.modernInvalidOutline.empty()) {
    const auto style = makeSolidPerimeterStyle(invalidVis, false);
    drawOutsetPerimeterSegments(ctx.drawList, camera, ctx.modernInvalidOutline,
                                activeFloor, style);
  }
}

} // namespace

void PreviewOverlayTileRenderer::renderEntries(const EntryRenderContext &ctx) {
  const auto dims = makePreviewDimsResolver(ctx.spriteManager, ctx.clientData);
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
      renderOccluderTile(ctx, *occ.tile, occ.worldPos, dims);
    } else {
      const auto &tile = ctx.tiles[entry.index];
      renderTileSprites(ctx, tile, entry.worldPos, dims);
    }
  }
}

void PreviewOverlayTileRenderer::renderTileSprites(
    const EntryRenderContext &ctx,
    const Services::Preview::PreviewTileData &tile,
    const Domain::Position &worldPos,
    const Rendering::SpriteDimensionsResolver &dims) {
  float accumulatedElevation = 0.0f;
  float zeroElevation = 0.0f;
  constexpr float kMaxElev = Config::Rendering::MAX_TILE_ELEVATION;
  auto &types = tile_item_types_scratch_;
  Rendering::ResolvedTileHooks previewHooks;
  resolvePreviewTileItemsAndHooks(tile, ctx.clientData, types, previewHooks);
  const bool replaceMapHooks = tile.replace_map_hooks;

  walkPreviewTileLayers(
      tile, types,
      [&](size_t i, bool applyElev) {
        float &elevRef = applyElev ? accumulatedElevation : zeroElevation;
        const ImU32 itemTint = resolvePreviewItemTintU32(
            tile, tile.items[i].role, ctx.baseTint, ctx.modernHighlight);
        renderItem(
            ctx,
            RenderPreviewItemOptions{
                .item = &tile.items[i],
                .worldPos = worldPos,
                .tintColor = itemTint,
                .applyElevation = applyElev,
                .clipToCoveredCells = false,
                .previewHookSouth = previewHooks.hook_south,
                .previewHookEast = previewHooks.hook_east,
                .replaceMapHooks = replaceMapHooks,
                .preResolvedType = types[i],
            },
            elevRef, dims);
      },
      [&]() {
        if (const Domain::Outfit *outfit =
                resolvePreviewCreatureOutfit(tile, ctx.clientData)) {
          glm::vec2 screenPos =
              previewTileToScreen(worldPos, ctx.viewFloor, ctx.cameraPos,
                                  ctx.viewportPos, ctx.viewportSize, ctx.zoom);
          const float elevWorldPx =
              (tile.items.empty() && !tile.replace_map_hooks && ctx.map)
                  ? Services::Preview::computeMapTileElevationPx(
                        ctx.map, worldPos, ctx.clientData, ctx.technicalItems)
                  : std::min(accumulatedElevation, kMaxElev);
          const float clampedElev = elevWorldPx * ctx.zoom;
          screenPos.x -= clampedElev;
          screenPos.y -= clampedElev;
          const ImU32 creatureTint = resolvePreviewItemTintU32(
              tile, tile.creature_role, ctx.baseTint, ctx.modernHighlight);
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
              .tint = creatureTint,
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
    const Domain::Position &worldPos,
    const Rendering::SpriteDimensionsResolver &dims) {
  constexpr float kMaxElev = Config::Rendering::MAX_TILE_ELEVATION;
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
            applyElev ? static_cast<int32_t>(std::lround(accumulatedElevation))
                      : 0;
        if (Services::Preview::itemOverlapsCoveredCells(
                *type, worldPos, elevPx, *ctx.occlusionScratch)) {
          const auto pItem = makePreviewItemFromDomain(*item);
          renderItem(
              ctx,
              RenderPreviewItemOptions{
                  .item = &pItem,
                  .worldPos = worldPos,
                  .tintColor = IM_COL32_WHITE,
                  .applyElevation = applyElev,
                  .clipToCoveredCells = true,
                  .preResolvedType = type,
              },
              accumulatedElevation, dims);
        } else if (applyElev && type->elevationPixels() > 0u) {
          accumulatedElevation = std::min(
              kMaxElev, accumulatedElevation +
                            static_cast<float>(type->elevationPixels()));
        }
      });
}

void PreviewOverlayTileRenderer::renderItem(
    const EntryRenderContext &ctx, const RenderPreviewItemOptions &opts,
    float &accumulatedElevationWorldPx,
    const Rendering::SpriteDimensionsResolver &dims) {
  if (!opts.item || opts.item->itemId == 0) {
    return;
  }
  const auto &item = *opts.item;
  const auto *itemType =
      opts.preResolvedType ? opts.preResolvedType
                           : ctx.clientData->getItemTypeByServerId(item.itemId);
  if (!itemType) {
    return;
  }

  const float tileSizePx = Config::Rendering::TILE_SIZE * ctx.zoom;
  const auto techIndicator = UI::Utils::resolveItemIndicator(
      itemType, ctx.clientData, ctx.technicalItems);
  if (techIndicator != Core::TileIndicatorType::None) {
    const glm::vec2 screenPos =
        previewTileToScreen(opts.worldPos, ctx.viewFloor, ctx.cameraPos,
                            ctx.viewportPos, ctx.viewportSize, ctx.zoom);
    const bool isInvalidTint = (opts.tintColor == kPreviewInvalidTileTint);
    UI::drawMapTileIndicator(
        ctx.drawList, techIndicator, ImVec2(screenPos.x, screenPos.y),
        ImVec2(screenPos.x + tileSizePx, screenPos.y + tileSizePx),
        isInvalidTint ? 0.45f : 0.60f);
    return;
  }
  if (itemType->sprite_ids.empty()) {
    return;
  }
  constexpr float kMaxElev = Config::Rendering::MAX_TILE_ELEVATION;
  const float elevWorldPx =
      opts.applyElevation
          ? std::min(accumulatedElevationWorldPx + item.elevationOffset,
                     kMaxElev)
          : 0.0f;

  const glm::vec2 screenPos =
      previewTileToScreen(opts.worldPos, ctx.viewFloor, ctx.cameraPos,
                          ctx.viewportPos, ctx.viewportSize, ctx.zoom);
  computePreviewItemPartRects(
      item, *itemType, opts.worldPos, screenPos, elevWorldPx, ctx.zoom,
      ctx.zoom, ctx.map, ctx.clientData, ctx.animTicks, ctx.animateItems,
      opts.previewHookSouth, opts.previewHookEast, opts.replaceMapHooks, dims,
      item_parts_scratch_);

  const float clipEps = computeCoveredCellClipEpsilonScreenPx(tileSizePx);
  for (const auto &part : item_parts_scratch_) {
    auto &tex = ctx.spriteCache->getTextureOrPlaceholder(part.spriteId);
    const float drawX = std::floor(part.left);
    const float drawY = std::floor(part.top);
    const float snappedW =
        std::max(1.0f, std::floor(part.left + part.width) - drawX);
    const float snappedH =
        std::max(1.0f, std::floor(part.top + part.height) - drawY);
    const Core::TextureHandle texHandle =
        Core::TextureHandle::fromUint(tex.id());
    if (opts.clipToCoveredCells) {
      forEachCoveredCellClip(
          drawX, drawY, snappedW, snappedH, screenPos, tileSizePx, clipEps,
          true, opts.worldPos, *ctx.occlusionScratch,
          [&](float rx0, float ry0, float rx1, float ry1, float fu0, float fv0,
              float fu1, float fv1) {
            UI::addImageNearest(ctx.drawList, texHandle, ImVec2(rx0, ry0),
                                ImVec2(rx1, ry1), ImVec2(fu0, fv0),
                                ImVec2(fu1, fv1), opts.tintColor);
          });
    } else {
      UI::addImageNearest(ctx.drawList, texHandle, ImVec2(drawX, drawY),
                          ImVec2(drawX + snappedW, drawY + snappedH),
                          ImVec2(0, 0), ImVec2(1, 1), opts.tintColor);
    }
  }

  if (opts.applyElevation && itemType->elevationPixels() > 0u) {
    accumulatedElevationWorldPx = std::min(
        kMaxElev, accumulatedElevationWorldPx +
                      static_cast<float>(itemType->elevationPixels()));
  }
}

void PreviewOverlayTileRenderer::renderTileOverlays(
    ImDrawList *drawList, const Services::Preview::PreviewTileData &tile,
    const Domain::Position &worldPos, int currentFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom, bool showSpecialTiles,
    const HighlightOverlayVisuals *modernVisuals,
    const HighlightOverlayVisuals *invalidVisuals,
    bool silhouettePrimaryActive) const {
  const float tileSizePx = Config::Rendering::TILE_SIZE * zoom;
  const bool isModern = (modernVisuals != nullptr && invalidVisuals != nullptr);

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
      const ImVec2 spawnTl(topLeftX, topLeftY);
      const ImVec2 spawnBr(topLeftX + spawnWidth, topLeftY + spawnWidth);
      if (isModern) {
        if (tile.is_invalid) {
          drawList->AddRectFilled(spawnTl, spawnBr, invalidVisuals->wash_color);
          drawModernHaloRect(drawList, spawnTl, spawnBr,
                             invalidVisuals->halo_color,
                             invalidVisuals->outline_color,
                             invalidVisuals->halo_width_px,
                             invalidVisuals->core_width_px);
        } else {
          const ImU32 pulsedCore = applyPulseAlpha(
              validBorder, modernVisuals->pulse_intensity, 0.86f, 0.14f);
          drawModernHaloRect(drawList, spawnTl, spawnBr,
                             modernVisuals->halo_color, pulsedCore,
                             modernVisuals->halo_width_px,
                             modernVisuals->core_width_px);
        }
      } else {
        if (tile.is_invalid) {
          drawList->AddRectFilled(spawnTl, spawnBr, IM_COL32(255, 48, 48, 64));
        }
        drawList->AddRect(spawnTl, spawnBr, spawnBorder, 0.0f, 2.0f,
                          ImDrawFlags_None);
      }
    }
    const ImVec2 centerTl(screenPos.x, screenPos.y);
    const ImVec2 centerBr(screenPos.x + tileSizePx, screenPos.y + tileSizePx);
    if (tile.is_invalid) {
      drawList->AddRectFilled(
          centerTl, centerBr,
          isModern ? invalidVisuals->wash_color : IM_COL32(255, 48, 48, 110));
    }
    const Core::TileIndicatorType indType =
        tile.spawn_is_npc ? Core::TileIndicatorType::NpcSpawn
                          : Core::TileIndicatorType::Spawn;
    UI::drawMapTileIndicator(drawList, indType, centerTl, centerBr,
                             tile.is_invalid ? 0.45f : 0.9f);
    if (isModern) {
      const ImU32 centerCore =
          tile.is_invalid
              ? invalidVisuals->outline_color
              : applyPulseAlpha(validBorder, modernVisuals->pulse_intensity,
                                0.88f, 0.12f);
      const ImU32 centerHalo =
          tile.is_invalid ? invalidVisuals->halo_color
                          : modernVisuals->halo_color;
      drawModernHaloRect(drawList, centerTl, centerBr, centerHalo, centerCore,
                         modernVisuals->perimeter_halo_width_px,
                         modernVisuals->perimeter_core_width_px);
    }
  }

  if (tile.indicator_type != Core::TileIndicatorType::None) {
    const glm::vec2 screenPos = previewTileToScreen(
        worldPos, currentFloor, cameraPos, viewportPos, viewportSize, zoom);
    const ImVec2 tl(screenPos.x, screenPos.y);
    const ImVec2 br(screenPos.x + tileSizePx, screenPos.y + tileSizePx);
    if (tile.is_invalid) {
      drawList->AddRectFilled(
          tl, br,
          isModern ? invalidVisuals->wash_color : IM_COL32(255, 48, 48, 110));
      if (!isModern) {
        drawList->AddRect(tl, br, IM_COL32(255, 64, 64, 220), 0.0f, 1.5f,
                          ImDrawFlags_None);
      }
    }
    UI::drawMapTileIndicator(drawList, tile.indicator_type, tl, br,
                             tile.is_invalid ? 0.45f : 0.9f);
    if (isModern) {
      if (tile.is_invalid) {
        drawModernHaloRect(drawList, tl, br, invalidVisuals->halo_color,
                           invalidVisuals->outline_color,
                           invalidVisuals->halo_width_px,
                           invalidVisuals->core_width_px);
      } else if (!silhouettePrimaryActive) {
        drawModernHaloRect(drawList, tl, br, modernVisuals->halo_color,
                           modernVisuals->outline_color,
                           modernVisuals->halo_width_px,
                           modernVisuals->core_width_px);
      }
    }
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
    if (isModern) {
      const ImU32 cyanCore = applyPulseAlpha(
          IM_COL32(0, 225, 245, 255), modernVisuals->pulse_intensity, 0.86f,
          0.14f);
      drawModernHaloRect(drawList, tl, br, modernVisuals->halo_color, cyanCore,
                         modernVisuals->halo_width_px,
                         modernVisuals->core_width_px);
    } else {
      drawList->AddRect(tl, br, IM_COL32(0, 225, 245, 220), 0.0f, 2.0f,
                        ImDrawFlags_None);
    }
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
  const bool isModern =
      ctx.highlightSettings != nullptr &&
      ctx.highlightSettings->mode == Core::HighlightMode::Modern;

  HighlightOverlayVisuals modernVisuals{};
  HighlightOverlayVisuals invalidVisuals{};
  HighlightOverlayVisuals destructiveVisuals{};
  if (isModern) {
    modernVisuals = resolveHighlightVisuals(
        ctx.highlightSettings, Core::HighlightContext::BrushPreview, ctx.zoom);
    invalidVisuals = resolveHighlightVisuals(
        ctx.highlightSettings, Core::HighlightContext::InvalidPreview,
        ctx.zoom);
    if (ctx.modernDestructiveAlert || !ctx.modernEraseFootprint.empty()) {
      destructiveVisuals = resolveHighlightVisuals(
          ctx.highlightSettings, Core::HighlightContext::DestructivePreview,
          ctx.zoom);
    }
  }
  const PreviewCameraAdapter camera(
      ctx.viewFloor, ctx.cameraPos, ctx.viewportPos, ctx.viewportSize,
      ctx.zoom);

  // Pass 2a: Precomputed merged horizontal zone wash spans (and LOD wash).
  if (isModern && ctx.modernPerimeterLod && ctx.skipSpritesForLod &&
      ctx.zoneSpans.empty() && !ctx.modernLodSpans.empty()) {
    const ImU32 washCol = ctx.modernDestructiveAlert
                              ? destructiveVisuals.wash_color
                              : modernVisuals.wash_color;
    drawAreaTileSpans(ctx.drawList, camera, ctx.modernLodSpans,
                      static_cast<int16_t>(ctx.viewFloor), washCol);
  }
  for (const auto &span : ctx.zoneSpans) {
    if (isModern && span.is_erase_footprint) {
      continue;
    }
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
    ImU32 fillCol =
        isModern ? invalidVisuals.wash_color : IM_COL32(255, 48, 48, 110);
    if (!span.is_invalid) {
      const uint32_t rawA = (span.zone_color >> 24) & 0xFFu;
      uint32_t a =
          ctx.skipSpritesForLod ? std::max<uint32_t>(rawA, 0x4Cu) : rawA;
      if (isModern && ctx.silhouetteAlertActive && !ctx.skipSpritesForLod) {
        a = std::min<uint32_t>(a, 0x24u);
      }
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
                       ctx.zoom, ctx.showSpecialTiles,
                       isModern ? &modernVisuals : nullptr,
                       isModern ? &invalidVisuals : nullptr,
                       ctx.silhouettePrimaryActive);
  }

  // Pass 2c: Precomputed zone & footprint perimeter edge segments.
  if (isModern) {
    renderModernPerimeterEdges(ctx, camera, modernVisuals, invalidVisuals,
                               destructiveVisuals);
  } else {
    drawEdgeSegments(ctx.drawList, ctx.zoneEdges, ctx.anchorWorldPos,
                     ctx.viewFloor, ctx.cameraPos, ctx.viewportPos,
                     ctx.viewportSize, ctx.zoom, true, 0u, 1.5f);
    drawEdgeSegments(ctx.drawList, ctx.outlineEdges, ctx.anchorWorldPos,
                     ctx.viewFloor, ctx.cameraPos, ctx.viewportPos,
                     ctx.viewportSize, ctx.zoom, false, ctx.tintColor,
                     outlineThickness);
  }
}

} // namespace MapEditor::Presentation
