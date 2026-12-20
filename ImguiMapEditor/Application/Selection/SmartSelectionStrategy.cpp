#include "SmartSelectionStrategy.h"
#include "Application/Selection/HoverContourOcclusion.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <algorithm>

namespace MapEditor::AppLogic {

using namespace Domain::Selection;

SmartSelectionStrategy::SmartSelectionStrategy(
    const Services::ClientDataService *client_data)
    : client_data_(client_data) {}

SelectionEntry
SmartSelectionStrategy::selectAt(const Domain::ChunkedMap *map,
                                 const Domain::Position &pos,
                                 const glm::vec2 & /*pixel_offset*/,
                                 const SelectionPickContext &ctx) const {
  const Domain::Tile *tile = map ? map->getTile(pos) : nullptr;
  if (!tile) {
    return SelectionEntry::invalid();
  }

  const bool show_spawns =
      ctx.view_settings ? ctx.view_settings->show_spawns : true;
  const bool show_creatures =
      ctx.view_settings ? ctx.view_settings->show_creatures : true;

  // Priority 1: Spawn center
  if (show_spawns && tile->hasSpawn()) {
    return SelectionEntry::forSpawn(pos);
  }

  // Priority 2: Creature
  if (show_creatures && tile->hasCreature()) {
    return SelectionEntry::forCreature(pos);
  }

  // Priority 3: Topmost item by render layer (OnTop > Common > OnBottom)
  const auto &items = tile->getItems();
  int best_layer = -1;
  size_t best_idx = 0;
  for (size_t i = items.size(); i > 0; --i) {
    const Domain::Item *item = items[i - 1].get();
    if (!item) continue;
    const Domain::ItemType *type = item->getType();
    if (!type && client_data_) {
      type = client_data_->getItemTypeByServerId(item->getServerId());
    }
    const int layer = (type && type->isOnTop()) ? 2
                      : (type && type->isOnBottom()) ? 0 : 1;
    if (layer > best_layer) {
      best_layer = layer;
      best_idx = i - 1;
      if (layer == 2) break;
    }
  }
  if (best_layer >= 0) {
    return SelectionEntry::forItem(pos, static_cast<uint32_t>(best_idx),
                                   items[best_idx]->getServerId());
  }

  // Priority 4: Ground item
  if (tile->hasGround()) {
    if (const Domain::Item *ground = tile->getGround()) {
      return SelectionEntry::forGround(pos, ground->getServerId());
    }
  }

  return SelectionEntry::invalid();
}

HoverTargetInfo SmartSelectionStrategy::pickHoverTarget(
    const Domain::ChunkedMap *map, const Domain::Position &pos,
    const glm::vec2 &pixel_offset, const SelectionPickContext &ctx) const {
  if (!map) {
    return HoverTargetInfo::invalid();
  }

  SelectionPickContext hover_ctx = ctx;
  hover_ctx.allow_lazy_decode = false;
  hover_ctx.build_hover_contour = true;
  hover_ctx.build_hover_hatch =
      ctx.selection_settings && ctx.selection_settings->hover_highlight_hatch;

  const SelectionEntry entry = selectAt(map, pos, pixel_offset, hover_ctx);
  if (!entry.isValid()) {
    return HoverTargetInfo::invalid();
  }

  HoverTargetInfo hit{
      entry,
      {0.0f, 0.0f},
      {Config::Rendering::TILE_SIZE, Config::Rendering::TILE_SIZE}};

  const int16_t active_floor = static_cast<int16_t>(
      std::clamp<int>(pos.z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR));
  HoverContourOcclusion::buildOccludedContour(
      *map, hit, client_data_, hover_ctx.sprite_manager, nullptr, hover_ctx,
      active_floor, active_floor, /*search_range=*/8);
  return hit;
}

} // namespace MapEditor::AppLogic
