#include "Services/Properties/PropertyTargetResolver.h"

#include "Core/Config.h"
#include "Core/FloorIterator.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace MapEditor::Services::Properties {

TargetResolveOptions TargetResolveOptions::fromViewSettings(
    const Services::ViewSettings *view_settings, bool pixel_perfect_active,
    const Domain::ItemDefinitionStore *item_store) noexcept {
  TargetResolveOptions opts{};
  opts.pixel_perfect_active = pixel_perfect_active;
  opts.item_store = item_store;
  if (view_settings) {
    opts.show_spawns = view_settings->show_spawns;
    opts.show_creatures = view_settings->show_creatures;
    opts.show_all_floors = view_settings->show_all_floors;
    opts.floor_visibility_mode = view_settings->floor_visibility_mode;
  }
  return opts;
}

namespace PropertyTargetResolver {

namespace {

using Domain::Selection::EntityType;
using Domain::Selection::SelectionEntry;

[[nodiscard]] const Domain::ItemType *
resolveItemType(const Domain::Item *item,
                const Domain::ItemDefinitionStore *store) noexcept {
  if (!item) return nullptr;
  if (const Domain::ItemType *type = item->getType()) return type;
  return store ? store->getItemTypeByServerId(item->getServerId()) : nullptr;
}

[[nodiscard]] bool
isBorderLayerItem(const Domain::Item *item,
                  const Domain::ItemDefinitionStore *store) noexcept {
  const Domain::ItemType *type = resolveItemType(item, store);
  return type != nullptr &&
         (type->isBorder() ||
          (type->isOnBottom() && type->alwaysOnTopOrder() == 1));
}

[[nodiscard]] int
itemRenderLayer(const Domain::Item *item,
                const Domain::ItemDefinitionStore *store) noexcept {
  const Domain::ItemType *type = resolveItemType(item, store);
  if (type && type->isOnTop()) return 2;
  if (type && type->isOnBottom()) return 0;
  return 1;
}

[[nodiscard]] const Domain::Item *
findTopmostItemByLayer(const Domain::Tile &tile,
                       const Domain::ItemDefinitionStore *store) noexcept {
  const auto &items = tile.getItems();
  int best_layer = -1;
  const Domain::Item *best_item = nullptr;
  for (size_t i = items.size(); i > 0; --i) {
    const Domain::Item *item = items[i - 1].get();
    if (!item) continue;
    const int layer = itemRenderLayer(item, store);
    if (layer > best_layer) {
      best_layer = layer;
      best_item = item;
      if (layer == 2) break;
    }
  }
  return best_item;
}

[[nodiscard]] PropertyTarget makeTarget(PropertyTargetKind kind,
                                        const Domain::Position &pos,
                                        uint64_t instance_id) {
  if (instance_id == 0u) return {};
  return PropertyTarget{.kind = kind, .pos = pos, .instance_id = instance_id};
}

[[nodiscard]] PropertyTarget
resolveFallbackForTile(const Domain::Tile &tile,
                       const TargetResolveOptions &options) {
  const Domain::Position &pos = tile.getPosition();
  if (options.show_spawns && tile.hasSpawn()) {
    if (auto t = makeTarget(PropertyTargetKind::Spawn, pos,
                            tile.getSpawn()->getInstanceId());
        t.isValid()) {
      return t;
    }
  }
  if (options.show_creatures && tile.hasCreature()) {
    if (auto t = makeTarget(PropertyTargetKind::Creature, pos,
                            tile.getCreature()->getInstanceId());
        t.isValid()) {
      return t;
    }
  }
  if (const Domain::Item *top =
          findTopmostItemByLayer(tile, options.item_store)) {
    if (auto t = makeTarget(PropertyTargetKind::Item, pos, top->getInstanceId());
        t.isValid()) {
      return t;
    }
  }
  if (const Domain::Item *ground = tile.getGround()) {
    return makeTarget(PropertyTargetKind::Item, pos, ground->getInstanceId());
  }
  return {};
}

[[nodiscard]] PropertyTarget
resolveFromSingleEntry(const Domain::Tile &tile, const SelectionEntry &entry) {
  const Domain::Position &pos = tile.getPosition();
  switch (entry.getType()) {
  case EntityType::Spawn:
    return tile.getSpawn()
               ? makeTarget(PropertyTargetKind::Spawn, pos,
                            tile.getSpawn()->getInstanceId())
               : PropertyTarget{};
  case EntityType::Creature:
    return tile.getCreature()
               ? makeTarget(PropertyTargetKind::Creature, pos,
                            tile.getCreature()->getInstanceId())
               : PropertyTarget{};
  case EntityType::Item: {
    const Domain::Item *it = tile.getItem(entry.getStackIndex());
    return it ? makeTarget(PropertyTargetKind::Item, pos, it->getInstanceId())
              : PropertyTarget{};
  }
  case EntityType::Ground:
    return tile.getGround()
               ? makeTarget(PropertyTargetKind::Item, pos,
                            tile.getGround()->getInstanceId())
               : PropertyTarget{};
  }
  return {};
}

[[nodiscard]] bool findItemPathRecursive(const Domain::Item *item,
                                         uint64_t instance_id,
                                         std::vector<uint64_t> &path) {
  if (!item) return false;
  if (item->getInstanceId() == instance_id) return true;
  if (!item->isContainer()) return false;
  path.push_back(item->getInstanceId());
  for (const auto &child : item->getContainerItems()) {
    if (findItemPathRecursive(child.get(), instance_id, path)) return true;
  }
  path.pop_back();
  return false;
}

[[nodiscard]] bool tileHasInspectableContent(const Domain::Tile &tile) noexcept {
  return tile.hasSpawn() || tile.hasCreature() || tile.hasGround() ||
         tile.getItemCount() > 0u;
}

} // namespace

TileSelectionClassification classifyTileSelection(
    const Domain::Tile &tile,
    const Services::Selection::SelectionService &selection,
    const Domain::ItemDefinitionStore *item_store) {
  const auto entries = selection.getEntriesAt(tile.getPosition());
  if (entries.empty()) return TileSelectionClassification::None;

  if (entries.size() == 1u) {
    switch (entries.front().getType()) {
    case EntityType::Item:
      return TileSelectionClassification::SingleItem;
    case EntityType::Ground:
      return TileSelectionClassification::SingleGround;
    case EntityType::Creature:
      return TileSelectionClassification::SingleCreature;
    case EntityType::Spawn:
      return TileSelectionClassification::SingleSpawn;
    }
    return TileSelectionClassification::None;
  }

  bool has_ground = false;
  bool has_border_item = false;
  for (const SelectionEntry &entry : entries) {
    if (entry.getType() == EntityType::Ground) {
      has_ground = true;
      continue;
    }
    if (entry.getType() == EntityType::Item &&
        isBorderLayerItem(tile.getItem(entry.getStackIndex()), item_store)) {
      has_border_item = true;
      continue;
    }
    return TileSelectionClassification::Multiple;
  }

  return (has_ground && has_border_item)
             ? TileSelectionClassification::GroundWithBorders
             : TileSelectionClassification::Multiple;
}

PropertyTarget resolveForTileOpen(
    const Domain::ChunkedMap &map,
    const Services::Selection::SelectionService *selection,
    const Domain::Position &pos, const TargetResolveOptions &options) {
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile) return {};

  if (selection && selection->hasSelectionAt(pos)) {
    const auto entries = selection->getEntriesAt(pos);
    if (entries.size() == 1u) {
      if (auto target = resolveFromSingleEntry(*tile, entries.front());
          target.isValid()) {
        return target;
      }
    } else if (entries.size() > 1u) {
      if (classifyTileSelection(*tile, *selection, options.item_store) ==
          TileSelectionClassification::GroundWithBorders) {
        if (const Domain::Item *g = tile->getGround()) {
          return makeTarget(PropertyTargetKind::Item, pos, g->getInstanceId());
        }
      }

      if (selection->isSpawnSelected(pos) && tile->hasSpawn()) {
        return makeTarget(PropertyTargetKind::Spawn, pos,
                          tile->getSpawn()->getInstanceId());
      }
      if (selection->isCreatureSelected(pos) && tile->hasCreature()) {
        return makeTarget(PropertyTargetKind::Creature, pos,
                          tile->getCreature()->getInstanceId());
      }

      int best_layer = -1;
      const Domain::Item *best_item = nullptr;
      const Domain::Item *top_border = nullptr;
      const auto &items = tile->getItems();
      for (size_t i = items.size(); i > 0; --i) {
        const auto idx = static_cast<uint32_t>(i - 1);
        if (!selection->isItemSelected(pos, idx) || !items[idx]) continue;
        const Domain::Item *item = items[idx].get();
        if (isBorderLayerItem(item, options.item_store)) {
          if (!top_border) top_border = item;
          continue;
        }
        if (const int layer = itemRenderLayer(item, options.item_store);
            layer > best_layer) {
          best_layer = layer;
          best_item = item;
        }
      }
      if (best_item) {
        return makeTarget(PropertyTargetKind::Item, pos,
                          best_item->getInstanceId());
      }
      if (selection->isGroundSelected(pos) && tile->hasGround()) {
        return makeTarget(PropertyTargetKind::Item, pos,
                          tile->getGround()->getInstanceId());
      }
      if (top_border) {
        return makeTarget(PropertyTargetKind::Item, pos,
                          top_border->getInstanceId());
      }
    }
  }

  return resolveFallbackForTile(*tile, options);
}

PropertyTarget resolveForDoubleClick(
    const Domain::ChunkedMap &map,
    const Services::Selection::SelectionService *selection,
    const Domain::Position &cursor_pos, const TargetResolveOptions &options) {
  Domain::Position resolved_pos = cursor_pos;
  const Domain::Tile *tile = map.getTile(resolved_pos);
  if ((!tile || !tileHasInspectableContent(*tile)) && options.show_all_floors) {
    const int16_t active_floor = std::clamp(
        cursor_pos.z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR);
    const auto vis = Core::FloorIterator::calculateRangeWithToggle(
        active_floor, true, options.floor_visibility_mode);
    const float base_off =
        Core::FloorIterator::getFloorOffset(active_floor, active_floor);
    for (int16_t z = static_cast<int16_t>(active_floor + 1);
         z <= static_cast<int16_t>(vis.start_z); ++z) {
      const float z_off = Core::FloorIterator::getFloorOffset(active_floor, z);
      const int32_t shift = static_cast<int32_t>(
          std::lround((z_off - base_off) / Config::Rendering::TILE_SIZE));
      const Domain::Position lower{cursor_pos.x + shift, cursor_pos.y + shift,
                                   z};
      if (const Domain::Tile *candidate = map.getTile(lower);
          candidate && tileHasInspectableContent(*candidate)) {
        resolved_pos = lower;
        tile = candidate;
        break;
      }
    }
  }

  return tile ? resolveForTileOpen(map, selection, resolved_pos, options)
              : PropertyTarget{};
}

ContextMenuTargetInfo resolveContextMenuCapability(
    const Domain::ChunkedMap &map,
    const Services::Selection::SelectionService *selection,
    const Domain::Position &pos, const TargetResolveOptions &options) {
  ContextMenuTargetInfo info{};
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile) return info;

  info.ground_item = tile->getGround();
  const size_t unique_tiles = selection ? selection->getUniqueTileCount() : 0u;
  if (selection) {
    info.selection_class =
        classifyTileSelection(*tile, *selection, options.item_store);
  }

  if (unique_tiles <= 1u) {
    info.can_browse_field = true;
    info.properties_target = resolveForTileOpen(map, selection, pos, options);
    info.can_open_properties = info.properties_target.isValid();
  }

  if (info.properties_target.kind == PropertyTargetKind::Item) {
    if (const Domain::Item *g = tile->getGround();
        g && g->getInstanceId() == info.properties_target.instance_id) {
      info.active_item = g;
    } else {
      for (const auto &item : tile->getItems()) {
        if (item &&
            item->getInstanceId() == info.properties_target.instance_id) {
          info.active_item = item.get();
          break;
        }
      }
    }
  }
  if (!info.active_item) {
    info.active_item = findTopmostItemByLayer(*tile, options.item_store);
    if (!info.active_item) info.active_item = tile->getGround();
  }
  return info;
}

PropertyTarget resolveFromSelectionEntry(
    const Domain::ChunkedMap &map,
    const Domain::Selection::SelectionEntry &entry) {
  if (!entry.isValid()) return {};
  const Domain::Tile *tile = map.getTile(entry.getPosition());
  return tile ? resolveFromSingleEntry(*tile, entry) : PropertyTarget{};
}

PropertyTarget resolveByInstanceId(const Domain::ChunkedMap &map,
                                   const Domain::Position &pos,
                                   uint64_t instance_id) {
  if (instance_id == 0u) return {};
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile) return {};

  if (const Domain::Spawn *s = tile->getSpawn();
      s && s->getInstanceId() == instance_id) {
    return makeTarget(PropertyTargetKind::Spawn, pos, instance_id);
  }
  if (const Domain::Creature *c = tile->getCreature();
      c && c->getInstanceId() == instance_id) {
    return makeTarget(PropertyTargetKind::Creature, pos, instance_id);
  }

  std::vector<uint64_t> path;
  if (findItemPathRecursive(tile->getGround(), instance_id, path)) {
    return {.kind = PropertyTargetKind::Item,
            .pos = pos,
            .instance_id = instance_id,
            .container_path = std::move(path)};
  }
  for (const auto &item : tile->getItems()) {
    path.clear();
    if (findItemPathRecursive(item.get(), instance_id, path)) {
      return {.kind = PropertyTargetKind::Item,
              .pos = pos,
              .instance_id = instance_id,
              .container_path = std::move(path)};
    }
  }
  return {};
}

} // namespace PropertyTargetResolver
} // namespace MapEditor::Services::Properties
