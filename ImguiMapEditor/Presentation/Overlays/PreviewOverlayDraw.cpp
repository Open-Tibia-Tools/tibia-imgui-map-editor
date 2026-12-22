#include "PreviewOverlay.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/TileFlagOverlay.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "Utils/PatternCalculator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace MapEditor::Rendering {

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
      outfit_renderer_.render(
          drawList, *outfit, clientData, spriteManager, spriteCache, screenPos,
          zoom, tile.creature_direction, 0, tintColor,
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

} // namespace MapEditor::Rendering
