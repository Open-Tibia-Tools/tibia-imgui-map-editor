#include "DoodadPlacementPlanner.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadRedoBorderPlanner.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include "Utils/PositionUtils.h"
#include <unordered_map>
#include <unordered_set>

namespace MapEditor::Brushes {

namespace {

int skipReasonPriority(DoodadBrush::PlacementSkipReason reason) noexcept {
  switch (reason) {
  case DoodadBrush::PlacementSkipReason::OutOfBounds:
    return 4;
  case DoodadBrush::PlacementSkipReason::BlockingTile:
    return 3;
  case DoodadBrush::PlacementSkipReason::DuplicateOwnItem:
    return 2;
  case DoodadBrush::PlacementSkipReason::OccupiedInPlan:
    return 1;
  }
  return 0;
}

Domain::Position absolutePosition(const Domain::Position &center,
                                  const Domain::Position &relative) {
  return {center.x + relative.x, center.y + relative.y,
          static_cast<int16_t>(center.z + relative.z)};
}

} // namespace

DoodadPlacementPlanner::RawStampEvaluation
DoodadPlacementPlanner::evaluateRawStamp(
    const Request &request, const DoodadBrush::DoodadLayout &rawStamp) {
  RawStampEvaluation eval;
  eval.rawStamp = rawStamp;
  eval.tileSkips.assign(rawStamp.size(), std::nullopt);

  // Pass 1: evaluate individual tile validity (bounds, blocking, duplicate).
  std::unordered_map<uint16_t, DoodadBrush::PlacementSkipReason> groupSkips;
  for (size_t i = 0; i < eval.rawStamp.size(); ++i) {
    const auto &tile = eval.rawStamp[i];
    const Domain::Position absPos =
        absolutePosition(request.center, tile.relativePosition);
    std::optional<DoodadBrush::PlacementSkipReason> reason;
    if (!isDoodadPositionInBounds(absPos, request.map)) {
      reason = DoodadBrush::PlacementSkipReason::OutOfBounds;
    } else if (request.map) {
      const auto *targetTile = request.map->getTile(absPos);
      if (!request.forcePlace && !request.brush.onBlocking_ &&
          tileIsBlockingForDoodad(targetTile)) {
        reason = DoodadBrush::PlacementSkipReason::BlockingTile;
      } else if (!request.forcePlace && !request.brush.onDuplicate_ &&
                 request.brush.tileHasOwnItem(targetTile)) {
        reason = DoodadBrush::PlacementSkipReason::DuplicateOwnItem;
      }
    }

    if (reason.has_value()) {
      eval.tileSkips[i] = *reason;
      const uint16_t groupId = tile.composite_group_id;
      if (groupId != 0) {
        auto [it, inserted] = groupSkips.emplace(groupId, *reason);
        if (!inserted &&
            skipReasonPriority(*reason) > skipReasonPriority(it->second)) {
          it->second = *reason;
        }
      }
    }
  }

  // Pass 2: propagate skip atomically across every tile in a failed composite.
  if (!groupSkips.empty()) {
    for (size_t i = 0; i < eval.rawStamp.size(); ++i) {
      const uint16_t groupId = eval.rawStamp[i].composite_group_id;
      if (groupId == 0) {
        continue;
      }
      if (const auto it = groupSkips.find(groupId); it != groupSkips.end()) {
        eval.tileSkips[i] = it->second;
      }
    }
  }

  // Pass 3: check OccupiedInPlan atomically per single or composite group.
  std::unordered_set<Domain::Position> occupiedAbs;
  std::unordered_map<uint16_t, std::vector<size_t>> compositeGroups;
  for (size_t i = 0; i < eval.rawStamp.size(); ++i) {
    if (eval.tileSkips[i].has_value()) {
      continue;
    }
    const uint16_t groupId = eval.rawStamp[i].composite_group_id;
    if (groupId == 0) {
      const Domain::Position absPos =
          absolutePosition(request.center, eval.rawStamp[i].relativePosition);
      if (!occupiedAbs.insert(absPos).second) {
        eval.tileSkips[i] = DoodadBrush::PlacementSkipReason::OccupiedInPlan;
      }
    } else {
      compositeGroups[groupId].push_back(i);
    }
  }

  for (size_t i = 0; i < eval.rawStamp.size(); ++i) {
    if (eval.tileSkips[i].has_value()) {
      continue;
    }
    const uint16_t groupId = eval.rawStamp[i].composite_group_id;
    if (groupId == 0) {
      continue;
    }
    auto it = compositeGroups.find(groupId);
    if (it == compositeGroups.end()) {
      continue;
    }
    const auto &indices = it->second;
    bool collision = false;
    for (const size_t idx : indices) {
      const Domain::Position absPos =
          absolutePosition(request.center, eval.rawStamp[idx].relativePosition);
      if (occupiedAbs.contains(absPos)) {
        collision = true;
        break;
      }
    }
    if (collision) {
      for (const size_t idx : indices) {
        eval.tileSkips[idx] = DoodadBrush::PlacementSkipReason::OccupiedInPlan;
      }
    } else {
      for (const size_t idx : indices) {
        occupiedAbs.insert(
            absolutePosition(request.center, eval.rawStamp[idx].relativePosition));
      }
    }
    compositeGroups.erase(it);
  }

  return eval;
}

std::vector<DoodadRedoBorderTouch> DoodadPlacementPlanner::buildRedoTouches(
    const Request &request, const DoodadBrush::DoodadLayout &layout) {
  if (!request.brush.redoBorders_) {
    return {};
  }

  std::vector<DoodadRedoBorderTouch> touches;
  std::unordered_map<Domain::Position, size_t> touchIndexes;
  const auto *clientData = request.clientData
                               ? request.clientData
                               : request.brush.registry_.getClientDataService();

  for (const auto &layoutTile : layout) {
    const auto absolute =
        absolutePosition(request.center, layoutTile.relativePosition);
    for (const auto &item : layoutTile.items) {
      if (item.itemId == 0) {
        continue;
      }

      const auto [it, inserted] =
          touchIndexes.emplace(absolute, touches.size());
      if (inserted) {
        touches.push_back({.position = absolute});
      }

      const uint16_t serverId = static_cast<uint16_t>(item.itemId);
      const Domain::ItemType *itemType =
          clientData ? clientData->getItemTypeByServerId(serverId) : nullptr;
      auto &touch = touches[it->second];
      if (itemType && itemType->isGround()) {
        touch.placedGround = true;
      } else if (isNonDecoWallBrushItem(request.brush.registry_, serverId)) {
        touch.placedWall = true;
      }
    }
  }

  return touches;
}

std::vector<Domain::Position> DoodadPlacementPlanner::buildAffectedPositions(
    const Request &request, const DoodadBrush::DoodadLayout &layout,
    const std::vector<DoodadRedoBorderTouch> &redoTouches) {
  std::vector<Domain::Position> positions;
  positions.reserve(layout.size() + redoTouches.size() * 9);

  for (const auto &layoutTile : layout) {
    const auto absPos =
        absolutePosition(request.center, layoutTile.relativePosition);
    if (isDoodadPositionInBounds(absPos, request.map)) {
      positions.push_back(absPos);
    }
  }

  for (const auto &position :
       buildDoodadRedoBorderPositions(redoTouches, request.map)) {
    positions.push_back(position);
  }

  return Utils::dedupeAndSortPositions(std::move(positions));
}

} // namespace MapEditor::Brushes
