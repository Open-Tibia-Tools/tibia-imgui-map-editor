#include "BrushFloorBelowOps.h"

#include "BrushRegistry.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Types/GroundBrush.h"
#include <algorithm>
#include <set>

namespace MapEditor::Brushes {

namespace {

bool isInMapBounds(const Domain::ChunkedMap &map, const Domain::Position &pos) {
  return pos.z >= Config::Map::MIN_FLOOR && pos.z <= Config::Map::MAX_FLOOR &&
         pos.x >= 0 && pos.y >= 0 &&
         pos.x < static_cast<int32_t>(map.getWidth()) &&
         pos.y < static_cast<int32_t>(map.getHeight());
}

void removeRegisteredBorders(Domain::Tile &tile, const BrushRegistry *registry) {
  if (!registry) {
    return;
  }
  tile.removeItemsIf([registry](const Domain::Item *item) {
    return item && registry->isRegisteredBorderItem(
                       static_cast<uint16_t>(item->getServerId()));
  });
}

void addWithNeighbors(const Domain::ChunkedMap &map,
                      const Domain::Position &pos,
                      std::set<Domain::Position> &out) {
  for (int32_t dy = -1; dy <= 1; ++dy) {
    for (int32_t dx = -1; dx <= 1; ++dx) {
      const Domain::Position n{pos.x + dx, pos.y + dy, pos.z};
      if (isInMapBounds(map, n)) {
        out.insert(n);
      }
    }
  }
}

} // namespace

bool shouldDrawOnFloorBelow(const IBrush *brush,
                            const Services::BrushSettingsService *settings,
                            uint32_t modifiers, bool eraseMode) noexcept {
  return !eraseMode && (modifiers & Modifiers::Alt) == 0 && brush != nullptr &&
         brush->getType() == BrushType::Ground && settings != nullptr &&
         settings->isDrawOnFloorBelow();
}

bool applyGroundFloorBelow(Domain::ChunkedMap &map,
                           Domain::History::HistoryManager &history,
                           const BrushRegistry *registry,
                           const GroundBrush &brush,
                           const std::vector<Domain::Position> &footprintTiles,
                           const DrawContext &ctx, int offsetX, int offsetY,
                           bool autoBorder,
                           std::vector<Domain::Position> &mutatedOut) {
  if (footprintTiles.empty()) {
    return false;
  }

  const int ox = std::clamp(offsetX, -1, 1);
  const int oy = std::clamp(offsetY, -1, 1);

  std::set<Domain::Position> currentSet;
  std::set<Domain::Position> belowSet;
  for (const auto &pos : footprintTiles) {
    if (!isInMapBounds(map, pos) || pos.z >= Config::Map::MAX_FLOOR) {
      continue;
    }
    const Domain::Position target{pos.x + ox, pos.y + oy,
                                  static_cast<int16_t>(pos.z + 1)};
    if (!isInMapBounds(map, target)) {
      continue;
    }
    currentSet.insert(pos);
    belowSet.insert(target);
  }
  if (belowSet.empty()) {
    return false;
  }

  std::set<Domain::Position> recordSet;
  for (const auto &p : belowSet) {
    addWithNeighbors(map, p, recordSet);
  }
  for (const auto &p : currentSet) {
    addWithNeighbors(map, p, recordSet);
  }
  for (const auto &p : recordSet) {
    history.recordTileBefore(p, map.getTile(p));
  }

  // 1. Draw ground on floor below (z + 1).
  for (const auto &belowPos : belowSet) {
    Domain::Tile *tile = map.getOrCreateTile(belowPos);
    if (!tile) {
      continue;
    }
    if (autoBorder) {
      removeRegisteredBorders(*tile, registry);
    }
    brush.placeGroundTile(*tile, ctx);
    map.markChanged();
  }

  // 2. Punch out ground and borders on current floor (z).
  std::vector<Domain::Position> erasedCurrent;
  for (const auto &pos : currentSet) {
    Domain::Tile *tile = map.getTile(pos);
    if (!tile || !tile->hasGround()) {
      continue;
    }
    removeRegisteredBorders(*tile, registry);
    tile->removeGround();
    tile->setGroundBrushId(InvalidBrushId);
    tile->setOptionalBorder(false);
    tile->setOptionalBorderBrushId(InvalidBrushId);
    tile->markDirty();
    if (!tile->hasSerializableContent() && !tile->hasOptionalBorder() &&
        !tile->isHouseExit() && tile->getWaypointBrushId() == InvalidBrushId) {
      map.removeTile(pos);
    }
    map.markChanged();
    erasedCurrent.push_back(pos);
  }

  // 3. Re-borderize affected areas on both floors.
  if (autoBorder) {
    std::set<Domain::Position> borderTargets;
    for (const auto &p : belowSet) {
      addWithNeighbors(map, p, borderTargets);
    }
    for (const auto &p : erasedCurrent) {
      addWithNeighbors(map, p, borderTargets);
    }
    for (const auto &p : currentSet) {
      addWithNeighbors(map, p, borderTargets);
    }
    for (const auto &p : borderTargets) {
      brush.rebuildTile(map, p);
    }
  }

  mutatedOut.assign(recordSet.begin(), recordSet.end());
  return true;
}

} // namespace MapEditor::Brushes
