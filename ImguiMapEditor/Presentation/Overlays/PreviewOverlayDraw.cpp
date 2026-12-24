#include "PreviewOverlay.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/TileFlagOverlay.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Services/Preview/PreviewInternalHelpers.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace MapEditor::Rendering {

namespace {

void emitClippedToCoveredCells(
    ImDrawList *drawList, ImTextureID texId, float drawX, float drawY, float w,
    float h, ImU32 tintColor, const glm::vec2 &anchorScreenPos,
    const Domain::Position &worldPos, float tileSizePx,
    const Services::Preview::PreviewOcclusionScratch &scratch) {
  if (w <= 0.0f || h <= 0.0f || tileSizePx <= 0.0f) return;
  const float eps = std::min(0.5f, tileSizePx * 0.1f);
  const int32_t txMin =
      worldPos.x + static_cast<int32_t>(std::floor((drawX + eps - anchorScreenPos.x) / tileSizePx));
  const int32_t txMax =
      worldPos.x + static_cast<int32_t>(std::floor((drawX + w - eps - anchorScreenPos.x) / tileSizePx));
  const int32_t tyMin =
      worldPos.y + static_cast<int32_t>(std::floor((drawY + eps - anchorScreenPos.y) / tileSizePx));
  const int32_t tyMax =
      worldPos.y + static_cast<int32_t>(std::floor((drawY + h - eps - anchorScreenPos.y) / tileSizePx));
  if (txMax < txMin || tyMax < tyMin || (txMax - txMin) > 8 || (tyMax - tyMin) > 8) return;
  for (int32_t ty = tyMin; ty <= tyMax; ++ty) {
    for (int32_t tx = txMin; tx <= txMax; ++tx) {
      if (!scratch.isCoveredCellOccludedBy(tx, ty, worldPos.z, worldPos.x, worldPos.y)) continue;
      const float cx0 = std::round(anchorScreenPos.x + static_cast<float>(tx - worldPos.x) * tileSizePx);
      const float cx1 = std::round(anchorScreenPos.x + static_cast<float>(tx + 1 - worldPos.x) * tileSizePx);
      const float cy0 = std::round(anchorScreenPos.y + static_cast<float>(ty - worldPos.y) * tileSizePx);
      const float cy1 = std::round(anchorScreenPos.y + static_cast<float>(ty + 1 - worldPos.y) * tileSizePx);
      const float rx0 = std::max(drawX, cx0), rx1 = std::min(drawX + w, cx1);
      const float ry0 = std::max(drawY, cy0), ry1 = std::min(drawY + h, cy1);
      if (rx1 <= rx0 || ry1 <= ry0) continue;
      drawList->AddImage(texId, ImVec2(rx0, ry0), ImVec2(rx1, ry1),
                         ImVec2((rx0 - drawX) / w, (ry0 - drawY) / h),
                         ImVec2((rx1 - drawX) / w, (ry1 - drawY) / h), tintColor);
    }
  }
}

} // namespace

void PreviewOverlay::renderTileSprites(
    ImDrawList *drawList, Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, OverlaySpriteCache *spriteCache,
    const Services::Preview::PreviewTileData &tile,
    const Domain::Position &worldPos, int currentFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom, ImU32 tintColor,
    const Domain::ChunkedMap *map, const AnimationTicks *animTicks,
    bool animateItems, bool animateCreatures) {
  float accumulatedElevation = 0.0f;
  const float maxElev = Config::Rendering::MAX_TILE_ELEVATION * zoom;
  const size_t itemCount = tile.items.size();
  std::array<const Domain::ItemType *, 32> stackTypes{};
  std::vector<const Domain::ItemType *> heapTypes;
  const Domain::ItemType **types = stackTypes.data();
  if (itemCount > stackTypes.size()) {
    heapTypes.assign(itemCount, nullptr);
    types = heapTypes.data();
  }
  ResolvedTileHooks previewHooks;
  for (size_t i = 0; i < itemCount; ++i) {
    const auto &it = tile.items[i];
    const auto *type = (clientData && it.itemId != 0) ? clientData->getItemTypeByServerId(it.itemId) : nullptr;
    types[i] = type;
    previewHooks.accumulate(type, it.itemId, clientData);
  }
  const bool replaceMapHooks = tile.replace_map_hooks;

  // Render Ground (0) -> OnBottom (1) -> Common (2) before Creature, then OnTop (3).
  for (int layer = 0; layer <= 2; ++layer) {
    for (size_t i = 0; i < itemCount; ++i) {
      if (Services::Preview::classifyItemRenderLayer(types[i]) == layer) {
        renderItem(drawList, clientData, spriteCache, tile.items[i], worldPos,
                   currentFloor, accumulatedElevation, cameraPos, viewportPos,
                   viewportSize, zoom, tintColor, map, animTicks, animateItems,
                   true, false, previewHooks.hook_south, previewHooks.hook_east,
                   previewHooks.wall_hook_fallback, replaceMapHooks, types[i]);
      }
    }
  }

  if (tile.creature_name.has_value() && clientData) {
    const Domain::Outfit *outfit = nullptr;
    if (tile.creature_outfit.has_value() &&
        (tile.creature_outfit->lookType > 0 ||
         tile.creature_outfit->lookItem > 0)) {
      outfit = &*tile.creature_outfit;
    } else if (const Domain::CreatureType *creatureType =
                   clientData->getCreatureType(tile.creature_name.value());
               creatureType && (creatureType->outfit.lookType > 0 ||
                                creatureType->outfit.lookItem > 0)) {
      outfit = &creatureType->outfit;
    }
    if (outfit) {
      glm::vec2 screenPos = tileToScreen(worldPos, currentFloor, cameraPos,
                                         viewportPos, viewportSize, zoom);
      const float clampedElev = std::min(accumulatedElevation, maxElev);
      screenPos.x -= clampedElev;
      screenPos.y -= clampedElev;
      outfit_renderer_.render(
          drawList, *outfit, clientData, spriteManager, spriteCache, screenPos,
          zoom, tile.creature_direction, 0, tintColor,
          animateCreatures && animTicks != nullptr,
          animTicks ? animTicks->creature_ms : 0);
    }
  }

  // OnTop items render above creatures with zero elevation shift (TileRenderer parity).
  float zeroElevation = 0.0f;
  for (size_t i = 0; i < itemCount; ++i) {
    if (Services::Preview::classifyItemRenderLayer(types[i]) == 3) {
      renderItem(drawList, clientData, spriteCache, tile.items[i], worldPos,
                 currentFloor, zeroElevation, cameraPos, viewportPos,
                 viewportSize, zoom, tintColor, map, animTicks, animateItems,
                 false, false, previewHooks.hook_south, previewHooks.hook_east,
                 previewHooks.wall_hook_fallback, replaceMapHooks, types[i]);
    }
  }
}

void PreviewOverlay::renderOccluderTile(
    ImDrawList *drawList, Services::ClientDataService *clientData,
    OverlaySpriteCache *spriteCache, const Domain::Tile &tile,
    const Domain::Position &worldPos, int currentFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom, const Domain::ChunkedMap *map,
    const AnimationTicks *animTicks, bool animateItems) {
  const float maxElev = Config::Rendering::MAX_TILE_ELEVATION * zoom;
  float accumulatedElevation = 0.0f;

  auto isDrawableOccluder = [&](const Domain::ItemType *type) {
    return type && type->isValidForRendering() && !type->sprite_ids.empty() &&
           UI::Utils::resolveItemIndicator(type, clientData, technical_items_) ==
               Core::TileIndicatorType::None;
  };
  auto resolveType = [clientData](const Domain::Item *item) {
    if (!item) return static_cast<const Domain::ItemType *>(nullptr);
    if (const auto *t = item->getType()) return t;
    return clientData->getItemTypeByServerId(item->getServerId());
  };
  auto drawOrAdvance = [&](const Domain::Item *item, const Domain::ItemType *type,
                           bool applyElev) {
    if (!isDrawableOccluder(type)) return;
    const int32_t elevPx =
        applyElev ? static_cast<int32_t>(std::lround(accumulatedElevation / zoom)) : 0;
    if (Services::Preview::itemOverlapsCoveredCells(*type, worldPos, elevPx,
                                                    occlusion_scratch_)) {
      Services::Preview::PreviewItemData pItem(item->getServerId(), item->getSubtype());
      renderItem(drawList, clientData, spriteCache, pItem, worldPos, currentFloor,
                 accumulatedElevation, cameraPos, viewportPos, viewportSize, zoom,
                 IM_COL32_WHITE, map, animTicks, animateItems, applyElev, true,
                 false, false, 0, false, type);
    } else if (applyElev && type->hasElevation()) {
      accumulatedElevation =
          std::min(maxElev, accumulatedElevation + static_cast<float>(type->elevation) * zoom);
    }
  };

  if (const auto *ground = tile.getGround()) {
    if (const auto *type = resolveType(ground)) drawOrAdvance(ground, type, true);
  }
  const auto &items = tile.getItems();
  for (int layer = 1; layer <= 2; ++layer) {
    for (const auto &item : items) {
      const auto *type = resolveType(item.get());
      if (type && Services::Preview::classifyItemRenderLayer(type) == layer) {
        drawOrAdvance(item.get(), type, true);
      }
    }
  }
  float zeroElevation = 0.0f;
  for (const auto &item : items) {
    const auto *type = resolveType(item.get());
    if (type && Services::Preview::classifyItemRenderLayer(type) == 3 &&
        isDrawableOccluder(type) &&
        Services::Preview::itemOverlapsCoveredCells(*type, worldPos, 0, occlusion_scratch_)) {
      Services::Preview::PreviewItemData pItem(item->getServerId(), item->getSubtype());
      renderItem(drawList, clientData, spriteCache, pItem, worldPos, currentFloor,
                 zeroElevation, cameraPos, viewportPos, viewportSize, zoom,
                 IM_COL32_WHITE, map, animTicks, animateItems, false, true,
                 false, false, 0, false, type);
    }
  }
}

void PreviewOverlay::renderTileOverlays(
    ImDrawList *drawList, const Services::Preview::PreviewTileData &tile,
    const Domain::Position &worldPos, int currentFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom) const {
  const float tileSizePx = Config::Rendering::TILE_SIZE * zoom;

  if (tile.has_spawn) {
    glm::vec2 screenPos = tileToScreen(worldPos, currentFloor, cameraPos,
                                       viewportPos, viewportSize, zoom);
    const ImU32 spawnBorder = tile.is_invalid
                                  ? IM_COL32(255, 64, 64, 220)
                                  : Config::Colors::SPAWN_RADIUS_BORDER;
    const int radius = tile.spawn_radius;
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
    const ImVec2 centerTl(screenPos.x, screenPos.y);
    const ImVec2 centerBr(screenPos.x + tileSizePx, screenPos.y + tileSizePx);
    if (tile.is_invalid) {
      drawList->AddRectFilled(centerTl, centerBr, IM_COL32(255, 48, 48, 110));
    }
    UI::drawMapTileIndicator(drawList, Core::TileIndicatorType::Spawn, centerTl,
                             centerBr, tile.is_invalid ? 0.45f : 0.9f);
  }

  if (tile.indicator_type != Core::TileIndicatorType::None) {
    glm::vec2 screenPos = tileToScreen(worldPos, currentFloor, cameraPos,
                                       viewportPos, viewportSize, zoom);
    const ImVec2 tl(screenPos.x, screenPos.y);
    const ImVec2 br(screenPos.x + tileSizePx, screenPos.y + tileSizePx);
    if (tile.is_invalid) {
      drawList->AddRectFilled(tl, br, IM_COL32(255, 48, 48, 110));
      drawList->AddRect(tl, br, IM_COL32(255, 64, 64, 220), 0.0f, 0, 1.5f);
    }
    UI::drawMapTileIndicator(drawList, tile.indicator_type, tl, br,
                             tile.is_invalid ? 0.45f : 0.9f);
  }
  if (show_special_tiles_ && tile.preview_flags != Domain::TileFlag::None) {
    glm::vec2 screenPos = tileToScreen(worldPos, currentFloor, cameraPos,
                                       viewportPos, viewportSize, zoom);
    TileFlagOverlay::drawTileFlagsWash(
        drawList, ImVec2(screenPos.x, screenPos.y),
        ImVec2(screenPos.x + tileSizePx, screenPos.y + tileSizePx),
        tile.preview_flags);
  }
  if (tile.is_floor_below_punch) {
    const glm::vec2 screenPos = tileToScreen(worldPos, currentFloor, cameraPos,
                                             viewportPos, viewportSize, zoom);
    const ImVec2 tl(screenPos.x + 1.0f, screenPos.y + 1.0f);
    const ImVec2 br(screenPos.x + tileSizePx - 1.0f,
                    screenPos.y + tileSizePx - 1.0f);
    drawList->AddRectFilled(tl, br, IM_COL32(0, 210, 235, 55));
    drawList->AddRect(tl, br, IM_COL32(0, 225, 245, 220), 0.0f, 0, 2.0f);
    drawList->AddLine(tl, br, IM_COL32(0, 225, 245, 140), 1.0f);
  }
}

void PreviewOverlay::renderItem(
    ImDrawList *drawList, Services::ClientDataService *clientData,
    OverlaySpriteCache *spriteCache,
    const Services::Preview::PreviewItemData &item,
    const Domain::Position &worldPos, int currentFloor,
    float &accumulatedElevation, const glm::vec2 &cameraPos,
    const glm::vec2 &viewportPos, const glm::vec2 &viewportSize, float zoom,
    ImU32 tintColor, const Domain::ChunkedMap *map,
    const AnimationTicks *animTicks, bool animateItems, bool applyElevation,
    bool clipToCoveredCells, bool previewHookSouth, bool previewHookEast,
    uint8_t previewWallFallback, bool replaceMapHooks,
    const Domain::ItemType *preResolvedType) {
  if (item.itemId == 0) {
    return;
  }
  const auto *itemType =
      preResolvedType ? preResolvedType
                      : clientData->getItemTypeByServerId(item.itemId);
  if (!itemType) {
    return;
  }

  const float tileSizePx = Config::Rendering::TILE_SIZE * zoom;
  const auto techIndicator =
      UI::Utils::resolveItemIndicator(itemType, clientData, technical_items_);
  if (techIndicator != Core::TileIndicatorType::None) {
    const glm::vec2 screenPos = tileToScreen(worldPos, currentFloor, cameraPos,
                                             viewportPos, viewportSize, zoom);
    const bool isInvalidTint = (tintColor == kInvalidTileTint);
    UI::drawMapTileIndicator(
        drawList, techIndicator, ImVec2(screenPos.x, screenPos.y),
        ImVec2(screenPos.x + tileSizePx, screenPos.y + tileSizePx),
        isInvalidTint ? 0.45f : 0.60f);
    return;
  }
  if (itemType->sprite_ids.empty()) {
    return;
  }
  const float maxElev = Config::Rendering::MAX_TILE_ELEVATION * zoom;
  const float elevOffset =
      applyElevation
          ? std::min(accumulatedElevation + item.elevationOffset * zoom, maxElev)
          : 0.0f;

  const auto layout = resolveItemPatternLayout(
      item, *itemType, worldPos, map, clientData, animTicks, animateItems,
      previewHookSouth, previewHookEast, previewWallFallback, replaceMapHooks);
  const int width = layout.width;
  const int height = layout.height;
  const int layers = layout.layers;
  const size_t patternOffset = layout.patternOffset;

  const glm::vec2 screenPos = tileToScreen(worldPos, currentFloor, cameraPos,
                                           viewportPos, viewportSize, zoom);
  const float offsetX = static_cast<float>(itemType->draw_offset_x) * zoom;
  const float offsetY = static_cast<float>(itemType->draw_offset_y) * zoom;
  const float seX = screenPos.x + tileSizePx - offsetX - elevOffset;
  const float seY = screenPos.y + tileSizePx - offsetY - elevOffset;

  constexpr size_t STACK_SLOTS = 256;
  constexpr size_t STACK_AXES = 16;
  std::array<Rendering::Texture *, STACK_SLOTS> stackTex{};
  std::vector<Rendering::Texture *> heapTex;
  const size_t totalSlots = static_cast<size_t>(width) * height * layers;
  Rendering::Texture **textures = stackTex.data();
  if (totalSlots > STACK_SLOTS) {
    heapTex.assign(totalSlots, nullptr);
    textures = heapTex.data();
  }

  std::array<int, STACK_AXES> stackColW{};
  std::array<int, STACK_AXES> stackRowH{};
  std::vector<int> heapColW;
  std::vector<int> heapRowH;
  int *colWidths = stackColW.data();
  int *rowHeights = stackRowH.data();
  if (width > static_cast<int>(STACK_AXES)) {
    heapColW.assign(static_cast<size_t>(width), 32);
    colWidths = heapColW.data();
  } else {
    std::fill(stackColW.begin(), stackColW.begin() + width, 32);
  }
  if (height > static_cast<int>(STACK_AXES)) {
    heapRowH.assign(static_cast<size_t>(height), 32);
    rowHeights = heapRowH.data();
  } else {
    std::fill(stackRowH.begin(), stackRowH.begin() + height, 32);
  }

  for (int cy = 0; cy < height; ++cy) {
    for (int cx = 0; cx < width; ++cx) {
      for (int layer = 0; layer < layers; ++layer) {
        size_t spriteIndex =
            ((patternOffset + layer) * height + cy) * width + cx;
        if (spriteIndex >= itemType->sprite_ids.size()) {
          spriteIndex %= itemType->sprite_ids.size();
        }
        const uint32_t spriteId = itemType->sprite_ids[spriteIndex];
        if (spriteId == 0) {
          continue;
        }
        auto &tex = spriteCache->getTextureOrPlaceholder(spriteId);
        colWidths[cx] =
            std::max(colWidths[cx], static_cast<int>(tex.getWidth()));
        rowHeights[cy] =
            std::max(rowHeights[cy], static_cast<int>(tex.getHeight()));
        textures[(static_cast<size_t>(cy) * width + cx) * layers + layer] = &tex;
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
        if (auto *tex = textures[(static_cast<size_t>(cy) * width + cx) * layers +
                                 layer]) {
          const float w = static_cast<float>(tex->getWidth()) * zoom;
          const float h = static_cast<float>(tex->getHeight()) * zoom;
          const float drawX = std::floor(cellSeX - w);
          const float drawY = std::floor(cellSeY - h);
          const float drawX1 = std::floor(cellSeX);
          const float drawY1 = std::floor(cellSeY);
          const float snappedW = std::max(1.0f, drawX1 - drawX);
          const float snappedH = std::max(1.0f, drawY1 - drawY);
          if (clipToCoveredCells) {
            emitClippedToCoveredCells(
                drawList, (ImTextureID)(intptr_t)tex->id(), drawX, drawY,
                snappedW, snappedH, tintColor, screenPos, worldPos, tileSizePx,
                occlusion_scratch_);
          } else {
            drawList->AddImage((ImTextureID)(intptr_t)tex->id(),
                               ImVec2(drawX, drawY),
                               ImVec2(drawX + snappedW, drawY + snappedH),
                               ImVec2(0, 0), ImVec2(1, 1), tintColor);
          }
        }
      }
      xOff += static_cast<float>(colWidths[cx]) * zoom;
    }
    yOff += static_cast<float>(rowHeights[cy]) * zoom;
  }

  if (applyElevation && itemType->hasElevation()) {
    accumulatedElevation = std::min(
        maxElev,
        accumulatedElevation + static_cast<float>(itemType->elevation) * zoom);
  }
}

void PreviewOverlay::drawEdgeSegments(
    ImDrawList *drawList, const std::vector<CachedEdgeSegment> &edges,
    const Domain::Position &anchorWorldPos, int viewFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom, bool useZoneColor,
    ImU32 fallbackColor, float thickness) const {
  const float vpMaxX = viewportPos.x + viewportSize.x;
  const float vpMaxY = viewportPos.y + viewportSize.y;
  for (const auto &e : edges) {
    const int16_t wz = static_cast<int16_t>(anchorWorldPos.z + e.z);
    if (wz < 0 || wz > 15) {
      continue;
    }
    const glm::vec2 p0 = tileToScreen(
        {anchorWorldPos.x + e.x0, anchorWorldPos.y + e.y0, wz}, viewFloor,
        cameraPos, viewportPos, viewportSize, zoom);
    const glm::vec2 p1 = tileToScreen(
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
      lineCol = kInvalidTileTint;
    }
    drawList->AddLine(ImVec2(p0.x, p0.y), ImVec2(p1.x, p1.y), lineCol,
                      thickness);
  }
}

void PreviewOverlay::renderEraseMaskPass(
    ImDrawList *drawList, const Domain::Position &anchorWorldPos, int viewFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom, float tileSizePx) const {
  if (cached_erase_spans_.empty()) {
    return;
  }
  const float vpMaxX = viewportPos.x + viewportSize.x;
  const float vpMaxY = viewportPos.y + viewportSize.y;
  const ImU32 maskColor = static_cast<ImU32>(Config::Colors::MAP_BACKGROUND);
  for (const auto &span : cached_erase_spans_) {
    const int16_t wz = static_cast<int16_t>(anchorWorldPos.z + span.z);
    if (wz < Config::Map::MIN_FLOOR || wz > Config::Map::MAX_FLOOR) {
      continue;
    }
    const glm::vec2 p0 = tileToScreen(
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

void PreviewOverlay::renderZoneAndOverlayPasses(
    ImDrawList *drawList,
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const Domain::Position &anchorWorldPos, int viewFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom, float tileSizePx,
    ImU32 tintColor, bool drawOutlineBorder, bool skipSpritesForLod) {
  ensurePass2ZoneGeometryBuilt(tiles, drawOutlineBorder);

  const float vpMaxX = viewportPos.x + viewportSize.x;
  const float vpMaxY = viewportPos.y + viewportSize.y;
  const float outlineThickness = std::max(1.0f, zoom * 1.5f);

  // Pass 2a: Precomputed merged horizontal zone wash spans.
  for (const auto &span : cached_zone_spans_) {
    const int16_t wz = static_cast<int16_t>(anchorWorldPos.z + span.z);
    if (wz < 0 || wz > 15) continue;
    const glm::vec2 p0 = tileToScreen(
        {anchorWorldPos.x + span.x0, anchorWorldPos.y + span.y, wz}, viewFloor,
        cameraPos, viewportPos, viewportSize, zoom);
    const float spanW = static_cast<float>(span.x1 - span.x0 + 1) * tileSizePx;
    const float vx0 = std::max(p0.x, viewportPos.x);
    const float vy0 = std::max(p0.y, viewportPos.y);
    const float vx1 = std::min(p0.x + spanW, vpMaxX);
    const float vy1 = std::min(p0.y + tileSizePx, vpMaxY);
    if (vx1 <= vx0 || vy1 <= vy0) continue;
    ImU32 fillCol = IM_COL32(255, 48, 48, 110);
    if (!span.is_invalid) {
      const uint32_t rawA = (span.zone_color >> 24) & 0xFFu;
      const uint32_t a = skipSpritesForLod ? std::max<uint32_t>(rawA, 0x4Cu) : rawA;
      fillCol = IM_COL32((span.zone_color >> 16) & 0xFFu,
                         (span.zone_color >> 8) & 0xFFu,
                         span.zone_color & 0xFFu, a);
    }
    drawList->AddRectFilled(ImVec2(vx0, vy0), ImVec2(vx1, vy1), fillCol);
  }

  // Pass 2b: Special tile overlays only (spawns, indicators, flags, punch holes).
  for (const size_t tileIdx : cached_special_overlay_indices_) {
    const auto &tile = tiles[tileIdx];
    const Domain::Position worldPos{
        anchorWorldPos.x + tile.relativePosition.x,
        anchorWorldPos.y + tile.relativePosition.y,
        static_cast<int16_t>(anchorWorldPos.z + tile.relativePosition.z)};
    if (worldPos.z < 0 || worldPos.z > 15) continue;
    const glm::vec2 screenPos = tileToScreen(worldPos, viewFloor, cameraPos,
                                             viewportPos, viewportSize, zoom);
    const float cullMargin =
        tile.has_spawn
            ? tileSizePx * static_cast<float>(std::max(tile.spawn_radius, 0) + 1)
            : tileSizePx * 3.0f;
    if (!isInViewport(screenPos, viewportPos, viewportSize, cullMargin)) continue;
    renderTileOverlays(drawList, tile, worldPos, viewFloor, cameraPos,
                       viewportPos, viewportSize, zoom);
  }

  // Pass 2c: Precomputed zone & footprint perimeter edge segments.
  drawEdgeSegments(drawList, cached_zone_edges_, anchorWorldPos, viewFloor,
                   cameraPos, viewportPos, viewportSize, zoom, true, 0u, 1.5f);
  drawEdgeSegments(drawList, cached_outline_edges_, anchorWorldPos, viewFloor,
                   cameraPos, viewportPos, viewportSize, zoom, false, tintColor,
                   outlineThickness);
}

} // namespace MapEditor::Rendering
