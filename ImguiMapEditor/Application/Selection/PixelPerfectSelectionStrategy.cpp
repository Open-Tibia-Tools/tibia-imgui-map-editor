#include "PixelPerfectSelectionStrategy.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "IO/ISpriteSource.h"
#include "IO/Readers/DatReaderBase.h"
#include "Services/ClientDataService.h"
#include "Utils/PatternCalculator.h"
#include "Utils/SpriteUtils.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace MapEditor::AppLogic {

using namespace Domain::Selection;

namespace {

EntityId makeEntityId(const Domain::Position &pos, EntityType type,
                      uint64_t local_id) {
  EntityId id;
  id.position = pos;
  id.type = type;
  id.local_id = local_id;
  return id;
}

bool hitTestDecodedSprite(const IO::DecodedSprite &sprite,
                          const glm::vec2 &local_pos, int cx, int cy,
                          uint8_t alpha_threshold) {
  if (!sprite.valid() || sprite.width == 0 || sprite.height == 0) {
    return false;
  }
  const int sw = static_cast<int>(sprite.width);
  const int sh = static_cast<int>(sprite.height);
  const int left = 32 - sw - cx * 32;
  const int top = 32 - sh - cy * 32;
  const int px = static_cast<int>(std::floor(local_pos.x)) - left;
  const int py = static_cast<int>(std::floor(local_pos.y)) - top;
  if (px < 0 || px >= sw || py < 0 || py >= sh) {
    return false;
  }
  const size_t pixel_index = (static_cast<size_t>(py) * sw + px) * 4u;
  if (pixel_index + 3u >= sprite.rgba_data.size()) {
    return false;
  }
  return sprite.rgba_data[pixel_index + 3u] > alpha_threshold;
}

} // namespace

PixelPerfectSelectionStrategy::PixelPerfectSelectionStrategy(
    Services::ClientDataService *client_data)
    : client_data_(client_data) {}

SelectionEntry
PixelPerfectSelectionStrategy::selectAt(const Domain::ChunkedMap *map,
                                        const Domain::Position &pos,
                                        const glm::vec2 &pixel_offset) const {
  if (!map) {
    return SelectionEntry{makeEntityId(pos, EntityType::Ground, 0), nullptr, 0};
  }

  constexpr int SEARCH_RANGE = 4;
  for (int dy = SEARCH_RANGE; dy >= 0; --dy) {
    for (int dx = SEARCH_RANGE; dx >= 0; --dx) {
      Domain::Position candidate_pos = {pos.x + dx, pos.y + dy, pos.z};
      const Domain::Tile *tile = map->getTile(candidate_pos);
      if (!tile) {
        continue;
      }

      glm::vec2 candidate_offset = pixel_offset - glm::vec2(dx * 32, dy * 32);
      auto result = findHitOnTile(tile, candidate_pos, candidate_offset);

      if (result.getType() == EntityType::Creature ||
          result.getType() == EntityType::Item ||
          result.getType() == EntityType::Spawn) {
        return result;
      }
      if (dx == 0 && dy == 0 && result.getType() == EntityType::Ground &&
          result.entity_ptr != nullptr) {
        return result;
      }
    }
  }

  return SelectionEntry{makeEntityId(pos, EntityType::Ground, 0), nullptr, 0};
}

SelectionEntry PixelPerfectSelectionStrategy::findHitOnTile(
    const Domain::Tile *tile, const Domain::Position &pos,
    const glm::vec2 &pixel_offset) const {
  if (!tile) {
    return SelectionEntry{makeEntityId(pos, EntityType::Ground, 0), nullptr, 0};
  }

  constexpr float kMaxElev = Config::Rendering::MAX_TILE_ELEVATION;
  bool tile_has_hook_south = false;
  bool tile_has_hook_east = false;

  if (tile->hasGround() && client_data_) {
    const auto *ground = tile->getGround();
    const auto *type = ground ? ground->getType() : nullptr;
    if (ground && !type) {
      type = client_data_->getItemTypeByServerId(ground->getServerId());
    }
    if (type) {
      tile_has_hook_south |= type->hookSouth();
      tile_has_hook_east |= type->hookEast();
    }
  }

  struct ItemRenderInfo {
    Domain::Item *item;
    glm::vec2 offset;
  };
  const auto &items = tile->getItems();
  std::vector<ItemRenderInfo> render_list;
  render_list.reserve(items.size());

  float accumulated_elevation = 0.0f;
  for (const auto &item_ptr : items) {
    if (!item_ptr) {
      continue;
    }
    Domain::Item *item = item_ptr.get();
    const auto *item_type =
        client_data_ ? client_data_->getItemTypeByServerId(item->getServerId())
                     : nullptr;
    if (item_type) {
      tile_has_hook_south |= item_type->hookSouth();
      tile_has_hook_east |= item_type->hookEast();
    }

    const float clamped = std::min(accumulated_elevation, kMaxElev);
    render_list.push_back({item, glm::vec2(-clamped, -clamped)});

    if (item_type && item_type->hasElevation()) {
      accumulated_elevation = std::min(
          kMaxElev,
          accumulated_elevation + static_cast<float>(item_type->elevation));
    }
  }

  // Check creature first using capped tile elevation
  if (tile->hasCreature()) {
    const Domain::Creature *creature = tile->getCreature();
    const glm::vec2 creature_offset =
        pixel_offset + glm::vec2(accumulated_elevation, accumulated_elevation);
    if (creature && hitTestCreature(creature, creature_offset, pos)) {
      return SelectionEntry{
          makeEntityId(pos, EntityType::Creature,
                       reinterpret_cast<uint64_t>(creature)),
          creature, 0};
    }
  }

  // Hit-test items top-to-bottom
  for (auto it = render_list.rbegin(); it != render_list.rend(); ++it) {
    const glm::vec2 effective_offset = pixel_offset - it->offset;
    if (hitTestItem(it->item, effective_offset, pos, tile_has_hook_south,
                    tile_has_hook_east)) {
      return SelectionEntry{makeEntityId(pos, EntityType::Item,
                                         reinterpret_cast<uint64_t>(it->item)),
                            it->item, it->item->getServerId()};
    }
  }

  if (tile->hasGround()) {
    auto *ground = tile->getGround();
    if (ground && hitTestItem(ground, pixel_offset, pos, tile_has_hook_south,
                              tile_has_hook_east)) {
      return SelectionEntry{makeEntityId(pos, EntityType::Ground, 0), ground,
                            ground->getServerId()};
    }
  }

  return SelectionEntry{makeEntityId(pos, EntityType::Ground, 0), nullptr, 0};
}

bool PixelPerfectSelectionStrategy::hitTestItem(
    const Domain::Item *item, const glm::vec2 &pixel_offset,
    const Domain::Position &tile_pos, bool tile_has_hook_south,
    bool tile_has_hook_east) const {
  if (!item || !client_data_) {
    return false;
  }

  const auto *item_type =
      client_data_->getItemTypeByServerId(item->getServerId());
  if (!item_type) {
    item_type = client_data_->getItemTypeByClientId(item->getServerId());
  }
  if (!item_type || item_type->sprite_ids.empty()) {
    return pixel_offset.x >= 0 && pixel_offset.x < 32 && pixel_offset.y >= 0 &&
           pixel_offset.y < 32;
  }

  // Sprites are drawn at tile_pos - draw_offset -> add draw_offset to click
  const glm::vec2 local_pos(
      pixel_offset.x + static_cast<float>(item_type->draw_offset_x),
      pixel_offset.y + static_cast<float>(item_type->draw_offset_y));

  const int width = std::max<int>(1, item_type->width);
  const int height = std::max<int>(1, item_type->height);
  const int layers = std::max<int>(1, item_type->layers);

  Utils::MapPatternContext pctx;
  pctx.tile_x = tile_pos.x;
  pctx.tile_y = tile_pos.y;
  pctx.tile_z = tile_pos.z;
  pctx.has_subtype = true;
  pctx.subtype = static_cast<uint16_t>(item->getSubtype());
  pctx.hook_south = tile_has_hook_south;
  pctx.hook_east = tile_has_hook_east;
  const auto pat = Utils::calculateMapPattern(*item_type, pctx);

  auto sprite_source = client_data_->getSpriteSource();
  if (!sprite_source) {
    return local_pos.x >= 0 && local_pos.x < 32 && local_pos.y >= 0 &&
           local_pos.y < 32;
  }

  const uint8_t alpha_thresh = (width == 1 && height == 1) ? 32 : 10;
  for (int cy = 0; cy < height; ++cy) {
    for (int cx = 0; cx < width; ++cx) {
      for (int layer = 0; layer < layers; ++layer) {
        const uint32_t sprite_index = Utils::SpriteUtils::getSpriteIndex(
            item_type, cx, cy, layer, pat.x, pat.y, pat.z, 0);
        if (sprite_index >= item_type->sprite_ids.size()) {
          continue;
        }
        const uint32_t sprite_id = item_type->sprite_ids[sprite_index];
        if (sprite_id == 0) {
          continue;
        }
        auto sprite = sprite_source->loadDecodedSprite(sprite_id);
        if (!sprite || !sprite->valid()) {
          continue;
        }
        if (hitTestDecodedSprite(*sprite, local_pos, cx, cy, alpha_thresh)) {
          return true;
        }
      }
    }
  }
  return false;
}

bool PixelPerfectSelectionStrategy::hitTestCreature(
    const Domain::Creature *creature, const glm::vec2 &pixel_offset,
    const Domain::Position &tile_pos) const {
  if (!creature || !client_data_) {
    return false;
  }

  Domain::Outfit outfit{};
  if (creature->outfit.lookType > 0 || creature->outfit.lookItem > 0) {
    outfit = creature->outfit;
  } else if (const Domain::CreatureType *ct =
                 client_data_->getCreatureType(creature->name)) {
    outfit = ct->outfit;
  } else {
    return pixel_offset.x >= 0 && pixel_offset.x < 32 && pixel_offset.y >= 0 &&
           pixel_offset.y < 32;
  }

  if (outfit.lookType == 0 && outfit.lookItem > 0) {
    Domain::Item disguised(outfit.lookItem);
    return hitTestItem(&disguised, pixel_offset, tile_pos, false, false);
  }

  if (outfit.lookType == 0) {
    return pixel_offset.x >= 0 && pixel_offset.x < 32 && pixel_offset.y >= 0 &&
           pixel_offset.y < 32;
  }

  const IO::ClientItem *outfit_data =
      client_data_->getOutfitData(outfit.lookType);
  if (!outfit_data) {
    return pixel_offset.x >= 0 && pixel_offset.x < 32 && pixel_offset.y >= 0 &&
           pixel_offset.y < 32;
  }

  const bool has_idle =
      outfit_data->has_frame_groups && !outfit_data->idle_sprite_ids.empty();
  const bool use_walk = !has_idle && outfit_data->has_frame_groups &&
                        !outfit_data->walk_sprite_ids.empty();
  const auto &sprites =
      has_idle ? outfit_data->idle_sprite_ids
               : (use_walk ? outfit_data->walk_sprite_ids
                           : outfit_data->sprite_ids);
  if (sprites.empty()) {
    return pixel_offset.x >= 0 && pixel_offset.x < 32 && pixel_offset.y >= 0 &&
           pixel_offset.y < 32;
  }

  const int width = std::max<int>(
      1, use_walk ? outfit_data->walk_width : outfit_data->width);
  const int height = std::max<int>(
      1, use_walk ? outfit_data->walk_height : outfit_data->height);
  const int pat_x = std::max<int>(
      1, use_walk ? outfit_data->walk_pattern_x : outfit_data->pattern_x);
  const int dir =
      ((static_cast<int>(creature->direction) % pat_x) + pat_x) % pat_x;

  const float offset_x =
      outfit_data->has_offset ? static_cast<float>(outfit_data->offset_x) : 0.0f;
  const float offset_y =
      outfit_data->has_offset ? static_cast<float>(outfit_data->offset_y) : 0.0f;
  const glm::vec2 adjusted_offset = pixel_offset + glm::vec2(offset_x, offset_y);

  auto sprite_source = client_data_->getSpriteSource();
  if (!sprite_source) {
    return adjusted_offset.x >= 0 && adjusted_offset.x < 32 &&
           adjusted_offset.y >= 0 && adjusted_offset.y < 32;
  }

  for (int cy = 0; cy < height; ++cy) {
    for (int cx = 0; cx < width; ++cx) {
      const uint32_t sprite_index = Utils::SpriteUtils::getOutfitSpriteIndex(
          outfit_data, use_walk, cx, cy, 0, dir, 0, 0, 0);
      if (sprite_index >= sprites.size()) {
        continue;
      }
      const uint32_t sprite_id = sprites[sprite_index];
      if (sprite_id == 0) {
        continue;
      }
      auto sprite = sprite_source->loadDecodedSprite(sprite_id);
      if (!sprite || !sprite->valid()) {
        continue;
      }
      if (hitTestDecodedSprite(*sprite, adjusted_offset, cx, cy, 32)) {
        return true;
      }
    }
  }
  return false;
}

} // namespace MapEditor::AppLogic
