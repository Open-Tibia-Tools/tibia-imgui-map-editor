#include "DragPreviewProvider.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "PreviewInternalHelpers.h"
#include <algorithm>
#include <unordered_map>

namespace MapEditor::Services::Preview {

namespace {

struct TilePreviewGroup {
  bool has_ground = false;
  std::vector<uint32_t> item_indices;
  bool has_creature = false;
  bool has_spawn = false;
};

} // namespace

DragPreviewProvider::DragPreviewProvider(
    const Selection::SelectionService &selectionService,
    const Domain::ChunkedMap *map, const Domain::Position &dragStartPos)
    : selection_service_(&selectionService), map_(map),
      dragStartPos_(dragStartPos), currentPos_(dragStartPos) {
  buildPreview();
}

bool DragPreviewProvider::isActive() const {
  return selection_service_ != nullptr && !selection_service_->isEmpty() &&
         map_ != nullptr;
}

Domain::Position DragPreviewProvider::getAnchorPosition() const {
  return currentPos_;
}

const std::vector<PreviewTileData> &DragPreviewProvider::getTiles() const {
  return tiles_;
}

PreviewBounds DragPreviewProvider::getBounds() const { return bounds_; }

void DragPreviewProvider::updateCursorPosition(const Domain::Position &cursor) {
  currentPos_ = cursor;
}

std::optional<PreviewFootprintMaskView>
DragPreviewProvider::getFootprintMask() const {
  if (relativeMask_.empty()) {
    return std::nullopt;
  }
  return PreviewFootprintMaskView{
      .mask = &relativeMask_,
      .origin = currentPos_,
      .is_world_space = false,
      .is_destructive = false,
      .is_invalid = false,
      .zone_color = 0u,
      .use_map_bounds = true,
  };
}

void DragPreviewProvider::buildPreview() {
  tiles_.clear();
  relativeMask_.clear();
  bounds_ = PreviewBounds{};

  if (!selection_service_ || selection_service_->isEmpty() || !map_) {
    return;
  }

  using Domain::Selection::EntityType;
  const auto entries = selection_service_->getAllEntries();

  std::unordered_map<Domain::Position, TilePreviewGroup> groups;
  groups.reserve(selection_service_->getUniqueTileCount());

  for (const auto &entry : entries) {
    if (!entry.isValid()) {
      continue;
    }
    auto &group = groups[entry.getPosition()];
    switch (entry.getType()) {
    case EntityType::Ground:
      group.has_ground = true;
      break;
    case EntityType::Item:
      group.item_indices.push_back(entry.getStackIndex());
      break;
    case EntityType::Creature:
      group.has_creature = true;
      break;
    case EntityType::Spawn:
      group.has_spawn = true;
      break;
    }
  }

  tiles_.reserve(groups.size());
  bool first = true;

  for (auto &[pos, group] : groups) {
    const Domain::Tile *tile = map_->getTile(pos);
    if (!tile) {
      continue;
    }

    PreviewTileData preview_tile;
    preview_tile.relativePosition = relativeToDragStart(pos);

    // Ground previews ground ONLY (never duplicates unselected stacked items).
    if (group.has_ground && tile->hasGround()) {
      if (const Domain::Item *ground = tile->getGround()) {
        preview_tile.addItem(ground->getServerId(),
                             static_cast<uint16_t>(ground->getSubtype()));
      }
    }

    // Selected stacked items previewed once each in ascending stack order.
    if (!group.item_indices.empty()) {
      std::sort(group.item_indices.begin(), group.item_indices.end());
      group.item_indices.erase(
          std::unique(group.item_indices.begin(), group.item_indices.end()),
          group.item_indices.end());

      const size_t item_count = tile->getItemCount();
      for (uint32_t idx : group.item_indices) {
        if (idx >= item_count) {
          continue;
        }
        if (const Domain::Item *item = tile->getItem(idx)) {
          preview_tile.addItem(item->getServerId(),
                               static_cast<uint16_t>(item->getSubtype()));
        }
      }
    }

    if (group.has_creature && tile->hasCreature()) {
      copyCreatureToPreview(preview_tile, tile->getCreature());
    }

    if (group.has_spawn && tile->hasSpawn()) {
      if (const Domain::Spawn *spawn = tile->getSpawn()) {
        preview_tile.has_spawn = true;
        preview_tile.spawn_is_npc = spawn->isNpcOnly();
        preview_tile.spawn_radius =
            spawn->isNpcOnly() ? spawn->effectiveRadius(true, true)
                               : spawn->effectiveRadius(false, false);
      }
    }

    if (!preview_tile.empty()) {
      if (first) {
        bounds_.minX = bounds_.maxX = preview_tile.relativePosition.x;
        bounds_.minY = bounds_.maxY = preview_tile.relativePosition.y;
        bounds_.minZ = bounds_.maxZ = preview_tile.relativePosition.z;
        first = false;
      } else {
        bounds_.expand(preview_tile.relativePosition);
      }
      (void)relativeMask_.set(preview_tile.relativePosition);
      tiles_.push_back(std::move(preview_tile));
    }
  }
}

} // namespace MapEditor::Services::Preview
