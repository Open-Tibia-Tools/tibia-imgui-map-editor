#include "Presentation/Overlays/PreviewOverlayTileRenderer.h"
#include "Core/Config.h"
#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "Presentation/Overlays/TileFlagOverlay.h"
#include "UI/Utils/IconTextureCache.h"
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
    drawList->AddRect(tl, br, haloCol, 0.0f, ImDrawFlags_None, haloW);
  }
  if (coreCol != 0u && coreW > 0.0f) {
    drawList->AddRect(tl, br, coreCol, 0.0f, ImDrawFlags_None, coreW);
  }
}

void drawDoorPreviewCornerBadge(ImDrawList *drawList,
                                Core::TileIndicatorType indicator,
                                const ImVec2 &br, bool isInvalid,
                                const UI::IconTextureCache *iconCache) {
  constexpr float kIconPx = 16.0f;
  constexpr float kPadPx = 1.0f;
  constexpr float kBoxPx = kIconPx + kPadPx * 2.0f;
  const ImVec2 boxBr(std::floor(br.x), std::floor(br.y));
  const ImVec2 boxTl(boxBr.x - kBoxPx, boxBr.y - kBoxPx);
  const ImVec2 iconTl(boxTl.x + kPadPx, boxTl.y + kPadPx);
  const ImVec2 iconBr(iconTl.x + kIconPx, iconTl.y + kIconPx);

  const UI::IconTextureCache::IconInfo icon =
      iconCache ? iconCache->getSmallIndicatorIcon(indicator)
                : UI::IconTextureCache::IconInfo{};
  if (icon.texture.isValid()) {
    const ImU32 bgCol = IM_COL32(18, 22, 28, 224);
    const ImU32 borderCol =
        isInvalid ? IM_COL32(255, 90, 90, 220) : IM_COL32(255, 255, 255, 130);
    drawList->AddRectFilled(boxTl, boxBr, bgCol, 2.0f);
    drawList->AddRect(boxTl, boxBr, borderCol, 2.0f, ImDrawFlags_None, 1.0f);
    UI::addImageNearest(drawList, icon.texture, iconTl, iconBr);
    return;
  }
  UI::drawTileIndicator(drawList, indicator, iconTl, iconBr, 1.0f);
}

} // namespace

void PreviewOverlayTileRenderer::renderTileOverlays(
    ImDrawList *drawList, const Services::Preview::PreviewTileData &tile,
    const Domain::Position &worldPos, int currentFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom, bool showSpecialTiles,
    const HighlightOverlayVisuals *modernVisuals,
    const HighlightOverlayVisuals *invalidVisuals,
    bool silhouettePrimaryActive,
    const UI::IconTextureCache *iconCache) const {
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
        drawList->AddRect(spawnTl, spawnBr, spawnBorder, 0.0f, ImDrawFlags_None,
                          2.0f);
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
        drawList->AddRect(tl, br, IM_COL32(255, 64, 64, 220), 0.0f,
                          ImDrawFlags_None, 1.5f);
      }
    }
    const bool isDoor = Core::isDoorIndicator(tile.indicator_type);
    if (!isDoor) {
      UI::drawMapTileIndicator(drawList, tile.indicator_type, tl, br,
                               tile.is_invalid ? 0.45f : 0.9f);
    }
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
    if (isDoor) {
      drawDoorPreviewCornerBadge(drawList, tile.indicator_type, br,
                                 tile.is_invalid, iconCache);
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
      drawList->AddRect(tl, br, IM_COL32(0, 225, 245, 220), 0.0f,
                        ImDrawFlags_None, 2.0f);
    }
    drawList->AddLine(tl, br, IM_COL32(0, 225, 245, 140), 1.0f);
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
  if (!ctx.drawList ||
      (ctx.specialOverlayIndices.empty() && !ctx.renderTileZoneWash)) {
    return;
  }
  const bool isModern =
      ctx.highlightSettings != nullptr &&
      ctx.highlightSettings->mode == Core::HighlightMode::Modern;

  HighlightOverlayVisuals modernVisuals{};
  HighlightOverlayVisuals invalidVisuals{};
  if (isModern) {
    modernVisuals = resolveHighlightVisuals(
        ctx.highlightSettings, Core::HighlightContext::BrushPreview, ctx.zoom);
    invalidVisuals = resolveHighlightVisuals(
        ctx.highlightSettings, Core::HighlightContext::InvalidPreview,
        ctx.zoom);
  }

  if (ctx.renderTileZoneWash) {
    const float vpMaxX = ctx.viewportPos.x + ctx.viewportSize.x;
    const float vpMaxY = ctx.viewportPos.y + ctx.viewportSize.y;
    for (const auto &tile : ctx.tiles) {
      if (tile.zone_color == 0u || (isModern && tile.is_erase_footprint)) {
        continue;
      }
      const Domain::Position worldPos{
          ctx.anchorWorldPos.x + tile.relativePosition.x,
          ctx.anchorWorldPos.y + tile.relativePosition.y,
          static_cast<int16_t>(ctx.anchorWorldPos.z + tile.relativePosition.z)};
      if (worldPos.z < Config::Map::MIN_FLOOR ||
          worldPos.z > Config::Map::MAX_FLOOR) {
        continue;
      }
      const glm::vec2 p0 = previewTileToScreen(
          worldPos, ctx.viewFloor, ctx.cameraPos, ctx.viewportPos,
          ctx.viewportSize, ctx.zoom);
      const float vx0 = std::max(p0.x, ctx.viewportPos.x);
      const float vy0 = std::max(p0.y, ctx.viewportPos.y);
      const float vx1 = std::min(p0.x + ctx.tileSizePx, vpMaxX);
      const float vy1 = std::min(p0.y + ctx.tileSizePx, vpMaxY);
      if (vx1 <= vx0 || vy1 <= vy0) {
        continue;
      }
      const ImU32 fillCol =
          tile.is_invalid
              ? (isModern ? invalidVisuals.wash_color
                          : IM_COL32(255, 48, 48, 110))
              : IM_COL32((tile.zone_color >> 16) & 0xFFu,
                         (tile.zone_color >> 8) & 0xFFu,
                         tile.zone_color & 0xFFu,
                         (tile.zone_color >> 24) & 0xFFu);
      ctx.drawList->AddRectFilled(ImVec2(vx0, vy0), ImVec2(vx1, vy1), fillCol);
    }
  }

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
                       ctx.silhouettePrimaryActive, ctx.iconCache);
  }
}

} // namespace MapEditor::Presentation
