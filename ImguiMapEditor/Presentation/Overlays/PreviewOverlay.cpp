#include "PreviewOverlay.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "OutfitOverlay.h"
#include "TileFlagOverlay.h"
#include "Core/Config.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "Utils/PatternCalculator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <vector>

namespace MapEditor::Rendering {

void PreviewOverlay::render(
    ImDrawList *drawList, Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, OverlaySpriteCache *spriteCache,
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const Domain::Position &anchorWorldPos, const glm::vec2 &cameraPos,
    const glm::vec2 &viewportPos, const glm::vec2 &viewportSize, float zoom,
    Services::Preview::PreviewStyle style, const Domain::ChunkedMap *map,
    const AnimationTicks *animTicks, bool animateItems, bool animateCreatures,
    int currentFloor) {
  if (!drawList || !clientData || !spriteCache || tiles.empty()) {
    return;
  }

  const int viewFloor =
      (currentFloor >= 0) ? currentFloor : static_cast<int>(anchorWorldPos.z);
  ImU32 tintColor = getStyleColor(style);
  float tileSizePx = Config::Rendering::TILE_SIZE * zoom;
  const bool drawOutlineBorder = style == Services::Preview::PreviewStyle::Outline;
  const float outlineThickness = std::max(1.0f, zoom * 1.5f);

  const auto hasRelativeTile = [&tiles](int x, int y, int z) {
    return std::any_of(
        tiles.begin(), tiles.end(),
        [x, y, z](const Services::Preview::PreviewTileData &candidate) {
          return candidate.relativePosition.x == x &&
                 candidate.relativePosition.y == y &&
                 candidate.relativePosition.z == z;
        });
  };

  sorted_indices_.resize(tiles.size());
  std::iota(sorted_indices_.begin(), sorted_indices_.end(), size_t{0});
  std::sort(sorted_indices_.begin(), sorted_indices_.end(),
            [&tiles](size_t a, size_t b) {
              const auto &pa = tiles[a].relativePosition;
              const auto &pb = tiles[b].relativePosition;
              if (pa.z != pb.z) {
                return pa.z > pb.z;
              }
              const int32_t da = pa.x + pa.y;
              const int32_t db = pb.x + pb.y;
              if (da != db) {
                return da < db;
              }
              return pa.x < pb.x;
            });

  for (const size_t tileIdx : sorted_indices_) {
    const auto &tile = tiles[tileIdx];
    Domain::Position worldPos;
    worldPos.x = anchorWorldPos.x + tile.relativePosition.x;
    worldPos.y = anchorWorldPos.y + tile.relativePosition.y;
    worldPos.z =
        static_cast<int16_t>(anchorWorldPos.z + tile.relativePosition.z);
    if (worldPos.z < 0 || worldPos.z > 15) {
      continue;
    }

    glm::vec2 screenPos = tileToScreen(worldPos, viewFloor, cameraPos,
                                       viewportPos, viewportSize, zoom);
    if (!isInViewport(screenPos, viewportPos, viewportSize, tileSizePx * 3)) {
      continue;
    }

    const ImU32 tileTint =
        tile.is_invalid ? IM_COL32(255, 64, 64, 160) : tintColor;
    renderTile(drawList, clientData, spriteManager, spriteCache, tile, worldPos,
               viewFloor, cameraPos, viewportPos, viewportSize, zoom, tileTint,
               map, animTicks, animateItems, animateCreatures);

    const auto &rel = tile.relativePosition;
    const ImVec2 topLeft(screenPos.x, screenPos.y);
    const ImVec2 topRight(screenPos.x + tileSizePx, screenPos.y);
    const ImVec2 bottomLeft(screenPos.x, screenPos.y + tileSizePx);
    const ImVec2 bottomRight(screenPos.x + tileSizePx,
                             screenPos.y + tileSizePx);
    if (tile.zone_color != 0) {
      auto sameZone = [&tiles, &tile](int x, int y, int z) {
        return std::any_of(tiles.begin(), tiles.end(), [&](const auto &c) {
          return c.relativePosition.x == x && c.relativePosition.y == y &&
                 c.relativePosition.z == z && c.zone_color == tile.zone_color;
        });
      };
      const ImU32 zBorder = IM_COL32((tile.zone_color >> 16) & 0xFF,
                                     (tile.zone_color >> 8) & 0xFF,
                                     tile.zone_color & 0xFF, 220);
      if (!sameZone(rel.x, rel.y - 1, rel.z)) drawList->AddLine(topLeft, topRight, zBorder, 1.5f);
      if (!sameZone(rel.x + 1, rel.y, rel.z)) drawList->AddLine(topRight, bottomRight, zBorder, 1.5f);
      if (!sameZone(rel.x, rel.y + 1, rel.z)) drawList->AddLine(bottomLeft, bottomRight, zBorder, 1.5f);
      if (!sameZone(rel.x - 1, rel.y, rel.z)) drawList->AddLine(topLeft, bottomLeft, zBorder, 1.5f);
    }
    if (!drawOutlineBorder) continue;
    if (!hasRelativeTile(rel.x, rel.y - 1, rel.z)) drawList->AddLine(topLeft, topRight, tileTint, outlineThickness);
    if (!hasRelativeTile(rel.x + 1, rel.y, rel.z)) drawList->AddLine(topRight, bottomRight, tileTint, outlineThickness);
    if (!hasRelativeTile(rel.x, rel.y + 1, rel.z)) drawList->AddLine(bottomLeft, bottomRight, tileTint, outlineThickness);
    if (!hasRelativeTile(rel.x - 1, rel.y, rel.z)) drawList->AddLine(topLeft, bottomLeft, tileTint, outlineThickness);
  }
}

void PreviewOverlay::renderCulled(
    ImDrawList *drawList, Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, OverlaySpriteCache *spriteCache,
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const Domain::Position &anchorWorldPos,
    const Services::Preview::PreviewBounds & /*bounds*/,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom,
    Services::Preview::PreviewStyle style, const Domain::ChunkedMap *map,
    const AnimationTicks *animTicks, bool animateItems, bool animateCreatures,
    int currentFloor) {
  render(drawList, clientData, spriteManager, spriteCache, tiles,
         anchorWorldPos, cameraPos, viewportPos, viewportSize, zoom, style, map,
         animTicks, animateItems, animateCreatures, currentFloor);
}

void PreviewOverlay::renderTile(
    ImDrawList *drawList, Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, OverlaySpriteCache *spriteCache,
    const Services::Preview::PreviewTileData &tile,
    const Domain::Position &worldPos, int currentFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom, ImU32 tintColor,
    const Domain::ChunkedMap *map, const AnimationTicks *animTicks,
    bool animateItems, bool animateCreatures) {
  float accumulatedElevation = 0.0f;
  const float tileSizePx = Config::Rendering::TILE_SIZE * zoom;
  const float maxElev = Config::Rendering::MAX_TILE_ELEVATION * zoom;

  auto classifyLayer = [clientData](const Services::Preview::PreviewItemData &item) {
    const auto *type =
        (clientData && item.itemId != 0)
            ? clientData->getItemTypeByServerId(item.itemId)
            : nullptr;
    if (!type) {
      return 2; // Common fallback
    }
    if (type->isGround()) {
      return 0;
    }
    if (type->isOnBottom()) {
      return 1;
    }
    if (type->isOnTop()) {
      return 3;
    }
    return 2;
  };

  // Render Ground (0) -> OnBottom (1) -> Common (2) before Creature, then OnTop (3).
  for (int layer = 0; layer <= 2; ++layer) {
    for (const auto &item : tile.items) {
      if (classifyLayer(item) == layer) {
        renderItem(drawList, clientData, spriteCache, item, worldPos,
                   currentFloor, accumulatedElevation, cameraPos, viewportPos,
                   viewportSize, zoom, tintColor, map, animTicks, animateItems,
                   true);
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
      static OutfitOverlay s_outfit_renderer;
      s_outfit_renderer.render(
          drawList, *outfit, clientData, spriteManager,
          spriteCache, screenPos, zoom, tile.creature_direction, 0, tintColor,
          animateCreatures && animTicks != nullptr,
          animTicks ? animTicks->creature_ms : 0);
    }
  }

  // OnTop items render above creatures with zero elevation shift (TileRenderer parity).
  float zeroElevation = 0.0f;
  for (const auto &item : tile.items) {
    if (classifyLayer(item) == 3) {
      renderItem(drawList, clientData, spriteCache, item, worldPos,
                 currentFloor, zeroElevation, cameraPos, viewportPos,
                 viewportSize, zoom, tintColor, map, animTicks, animateItems,
                 false);
    }
  }

  if (tile.has_spawn) {
    glm::vec2 screenPos = tileToScreen(worldPos, currentFloor, cameraPos,
                                       viewportPos, viewportSize, zoom);
    const ImU32 spawnBorder = Config::Colors::SPAWN_RADIUS_BORDER;
    int radius = tile.spawn_radius;
    float spawnWidth = (radius * 2 + 1) * tileSizePx;
    float topLeftX = screenPos.x - (radius * tileSizePx);
    float topLeftY = screenPos.y - (radius * tileSizePx);
    drawList->AddRect(ImVec2(topLeftX, topLeftY),
                      ImVec2(topLeftX + spawnWidth, topLeftY + spawnWidth),
                      spawnBorder, 0.0f, 0, 2.0f);
    UI::drawMapTileIndicator(
        drawList, Core::TileIndicatorType::Spawn,
        ImVec2(screenPos.x, screenPos.y),
        ImVec2(screenPos.x + tileSizePx, screenPos.y + tileSizePx), 0.9f);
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
  if (tile.preview_flags != Domain::TileFlag::None) {
    glm::vec2 screenPos = tileToScreen(worldPos, currentFloor, cameraPos,
                                       viewportPos, viewportSize, zoom);
    TileFlagOverlay::drawTileFlagsWash(
        drawList, ImVec2(screenPos.x, screenPos.y),
        ImVec2(screenPos.x + tileSizePx, screenPos.y + tileSizePx),
        tile.preview_flags);
  }
  if (tile.zone_color != 0) {
    glm::vec2 screenPos = tileToScreen(worldPos, currentFloor, cameraPos,
                                       viewportPos, viewportSize, zoom);
    const ImU32 fillColor = tile.is_invalid
                                ? IM_COL32(255, 48, 48, 110)
                                : IM_COL32((tile.zone_color >> 16) & 0xFF,
                                           (tile.zone_color >> 8) & 0xFF,
                                           tile.zone_color & 0xFF,
                                           (tile.zone_color >> 24) & 0xFF);
    drawList->AddRectFilled(ImVec2(screenPos.x, screenPos.y),
                            ImVec2(screenPos.x + tileSizePx,
                                   screenPos.y + tileSizePx),
                            fillColor);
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
    const AnimationTicks *animTicks, bool animateItems, bool applyElevation) {
  if (item.itemId == 0) {
    return;
  }
  const auto *itemType = clientData->getItemTypeByServerId(item.itemId);
  if (!itemType) {
    return;
  }

  const float tileSizePx = Config::Rendering::TILE_SIZE * zoom;
  const auto techIndicator =
      UI::Utils::resolveItemIndicator(itemType, clientData, technical_items_);
  if (techIndicator != Core::TileIndicatorType::None) {
    const glm::vec2 screenPos = tileToScreen(worldPos, currentFloor, cameraPos,
                                             viewportPos, viewportSize, zoom);
    const bool isInvalidTint = (tintColor == IM_COL32(255, 64, 64, 160));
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
          ? std::min(accumulatedElevation + item.elevationOffset, maxElev)
          : 0.0f;

  const int width = std::max(1, static_cast<int>(itemType->width));
  const int height = std::max(1, static_cast<int>(itemType->height));
  const int layers = std::max(1, static_cast<int>(itemType->layers));
  const int patX = std::max(1, static_cast<int>(itemType->pattern_x));
  const int patY = std::max(1, static_cast<int>(itemType->pattern_y));
  const int patZ = std::max(1, static_cast<int>(itemType->pattern_z));
  const int frames = std::max(1, static_cast<int>(itemType->frames));

  Utils::MapPatternContext pctx;
  pctx.tile_x = worldPos.x;
  pctx.tile_y = worldPos.y;
  pctx.tile_z = worldPos.z;
  pctx.has_subtype = true;
  pctx.subtype = static_cast<uint16_t>(item.subtype);

  if (itemType->isHangable()) {
    pctx.hook_south |= itemType->hookSouth();
    pctx.hook_east |= itemType->hookEast();
    if (map) {
      if (const auto *mapTile = map->getTile(worldPos)) {
        auto checkHook = [&](const Domain::Item *ti) {
          if (!ti) {
            return;
          }
          const auto *t = ti->getType();
          if (!t) {
            t = clientData->getItemTypeByServerId(ti->getServerId());
          }
          if (t) {
            pctx.hook_south |= t->hookSouth();
            pctx.hook_east |= t->hookEast();
          }
        };
        if (mapTile->hasGround()) {
          checkHook(mapTile->getGround());
        }
        for (const auto &ti : mapTile->getItems()) {
          checkHook(ti.get());
        }
      }
    }
  }

  const auto pat = Utils::calculateMapPattern(*itemType, pctx);
  const int frame =
      (animateItems && animTicks && frames > 1)
          ? ItemAnimation::getPhase(*itemType, animTicks->global_ms, worldPos.x,
                                    worldPos.y, worldPos.z)
          : 0;

  const size_t patternOffset = static_cast<size_t>(
      ((((frame % frames) * patZ + pat.z) * patY + pat.y) * patX + pat.x) *
      layers);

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
          const float drawX = std::round(cellSeX - w);
          const float drawY = std::round(cellSeY - h);
          drawList->AddImage((ImTextureID)(intptr_t)tex->id(),
                             ImVec2(drawX, drawY), ImVec2(drawX + w, drawY + h),
                             ImVec2(0, 0), ImVec2(1, 1), tintColor);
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

glm::vec2 PreviewOverlay::tileToScreen(const Domain::Position &pos,
                                       int currentFloor,
                                       const glm::vec2 &cameraPos,
                                       const glm::vec2 &viewportPos,
                                       const glm::vec2 &viewportSize,
                                       float zoom) const {
  const float floorOffset =
      FloorIterator::getFloorOffset(currentFloor, pos.z) * zoom;
  glm::vec2 localOffset(static_cast<float>(pos.x) - cameraPos.x,
                        static_cast<float>(pos.y) - cameraPos.y);
  localOffset *= Config::Rendering::TILE_SIZE * zoom;
  localOffset.x -= floorOffset;
  localOffset.y -= floorOffset;
  return viewportPos + viewportSize * 0.5f + localOffset;
}

ImU32 PreviewOverlay::getStyleColor(Services::Preview::PreviewStyle style) {
  switch (style) {
  case Services::Preview::PreviewStyle::Ghost:
    return IM_COL32(180, 200, 255, 153);
  case Services::Preview::PreviewStyle::Outline:
    return IM_COL32(240, 245, 255, 180);
  case Services::Preview::PreviewStyle::Tinted:
    return IM_COL32(160, 255, 160, 180);
  default:
    return IM_COL32(180, 200, 255, 153);
  }
}

bool PreviewOverlay::isInViewport(const glm::vec2 &screenPos,
                                  const glm::vec2 &viewportPos,
                                  const glm::vec2 &viewportSize,
                                  float margin) const {
  return screenPos.x >= viewportPos.x - margin &&
         screenPos.x <= viewportPos.x + viewportSize.x + margin &&
         screenPos.y >= viewportPos.y - margin &&
         screenPos.y <= viewportPos.y + viewportSize.y + margin;
}

} // namespace MapEditor::Rendering
