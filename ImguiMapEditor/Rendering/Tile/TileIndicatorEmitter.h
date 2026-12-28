#pragma once

#include "Core/TileIndicatorTypes.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Utils/SpriteEmitter.h"
#include "Services/ClientDataService.h"
#include "Services/TechnicalItemRegistry.h"

#include <cmath>
#include <cstdint>

namespace MapEditor::Rendering {

struct TileRenderMeta {
  uint32_t house_id = 0;
  bool is_house_tile = false;
  bool is_tile_blocking = false;
  bool has_ground = true;
};

[[nodiscard]] inline bool
isItemRenderInvalid(const Domain::Item *item, const Domain::ItemType *type,
                    bool disallow_deprecated_items) noexcept {
  if (!item || !type || !type->isValidForRendering() ||
      item->isInvalidOtbmItem()) {
    return true;
  }
  if (disallow_deprecated_items && type->isDeprecated()) {
    return true;
  }
  return false;
}

[[nodiscard]] inline Core::TileIndicatorType
classifyTechnicalItem(const Domain::ItemType *type,
                      const Services::ClientDataService *client_data,
                      const Services::TechnicalItemRegistry *tech_items) noexcept {
  if (!type || !tech_items) {
    return Core::TileIndicatorType::None;
  }
  const bool has_otb =
      client_data &&
      client_data->getDataSource() != Domain::ItemDataSource::Protobuf;
  return tech_items->classify(type->server_id, type->client_id, has_otb);
}

[[nodiscard]] inline bool
tileHasNonTechBlocking(const Domain::Tile &tile,
                       const Services::ClientDataService *client_data,
                       const Services::TechnicalItemRegistry *tech_items) noexcept {
  if (!tile.hasGround() && !tile.getItems().empty()) {
    return true;
  }
  auto isNonTechBlocking = [&](const Domain::Item *item) noexcept {
    if (!item) return false;
    const auto *type = item->getType();
    if (!type && client_data) {
      type = client_data->getItemTypeByServerId(item->getServerId());
    }
    if (!type || !type->isBlocking()) return false;
    return classifyTechnicalItem(type, client_data, tech_items) !=
           Core::TileIndicatorType::TechInvisibleWall;
  };
  if (tile.hasGround() && isNonTechBlocking(tile.getGround())) {
    return true;
  }
  for (const auto &item : tile.getItems()) {
    if (isNonTechBlocking(item.get())) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] inline uint32_t
buildSpriteRenderFlags(bool is_ground, bool is_border, bool is_blocking,
                       bool is_house_tile, bool is_selected) noexcept {
  using namespace Core::TileRenderFlags;
  uint32_t flags = 0u;
  if (is_ground) flags |= IS_GROUND;
  if (is_border) flags |= IS_BORDER;
  if (is_blocking) flags |= IS_BLOCKING;
  if (is_house_tile) flags |= IS_HOUSE_TILE;
  if (is_selected) flags |= IS_SELECTED;
  return flags;
}

inline void emitGpuTileIndicator(SpriteEmitter &emitter, float screen_x,
                                 float screen_y, float size,
                                 Core::TileIndicatorType type, float alpha,
                                 bool is_selected = false) {
  if (type == Core::TileIndicatorType::None) {
    return;
  }
  const float rgb = is_selected ? 0.5f : 1.0f;
  const uint32_t flags =
      (static_cast<uint32_t>(type) & Core::TileRenderFlags::INDICATOR_MASK) |
      (is_selected ? Core::TileRenderFlags::IS_SELECTED : 0u);
  if (emitter.hasTileCache()) {
    emitter.emitById(std::round(screen_x), std::round(screen_y), size, size, 0u,
                       rgb, rgb, rgb, alpha, flags, 0u);
  } else {
    AtlasRegion dummy{};
    emitter.emit(std::round(screen_x), std::round(screen_y), size, size, dummy,
                 rgb, rgb, rgb, alpha, flags, 0u);
  }
}

inline void emitTilePostIndicators(SpriteEmitter &emitter,
                                   const Domain::Tile &tile, float screen_x,
                                   float screen_y, float size, float alpha) {
  if (tile.hasOpaqueData() && tile.getOpaqueData()->hasContent()) {
    emitGpuTileIndicator(emitter, screen_x, screen_y, size,
                         Core::TileIndicatorType::InvalidZone, alpha, false);
  }
  if (tile.isHouseExit()) {
    emitGpuTileIndicator(emitter, screen_x, screen_y, size,
                         Core::TileIndicatorType::HouseEntry, alpha, false);
  }
}

} // namespace MapEditor::Rendering
