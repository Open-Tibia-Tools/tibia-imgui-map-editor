#include "RoomOverlayFillStrategy.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/TileZoneStoreBase.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include <unordered_set>

namespace MapEditor::Services::Map::Fill {

namespace {
constexpr size_t kMaxRoomFillTiles = 4096;
constexpr int32_t kMaxRoomFillRadius = 128;
constexpr uint32_t kHouseFillColorArgb = 0x5538C890u;
constexpr uint32_t kEraseColorArgb = 0x55FF6E6Eu;

[[nodiscard]] uint32_t colorForFlag(Domain::TileFlag flag) noexcept {
  switch (flag) {
  case Domain::TileFlag::ProtectionZone:
    return 0x5522CC66u;
  case Domain::TileFlag::NoPvp:
    return 0x554499FFu;
  case Domain::TileFlag::NoLogout:
    return 0x55FFAA33u;
  case Domain::TileFlag::PvpZone:
    return 0x55EE4444u;
  default:
    return 0x5566CCEEu;
  }
}

[[nodiscard]] std::vector<Domain::Position>
collectTargetPositions(const FillContext &ctx,
                       const Domain::Position &cursorPos,
                       std::span<const Domain::Position> selectionMask,
                       bool *outSelectionMasked, bool *outCapped) {
  if (outCapped) {
    *outCapped = false;
  }
  if (!selectionMask.empty()) {
    *outSelectionMasked = true;
    const auto normalized = normalizeSelectionMask(selectionMask);
    if (!isCursorInsideSelectionMask(cursorPos, normalized)) {
      return {};
    }
    std::vector<Domain::Position> result;
    result.reserve(std::min<size_t>(normalized.size(), kMaxRoomFillTiles));
    for (const auto &p : normalized) {
      if (!withinMapBounds(*ctx.map, p.x, p.y, p.z)) {
        continue;
      }
      const auto *tile = ctx.map->getTile(p);
      if (!tile || !tile->hasGround()) {
        continue;
      }
      if (result.size() >= kMaxRoomFillTiles) {
        if (outCapped) {
          *outCapped = true;
        }
        break;
      }
      result.push_back(p);
    }
    return result;
  }

  *outSelectionMasked = false;
  return collectRoomFloorRegion(*ctx.map, ctx.registry, ctx.clientData,
                                cursorPos, kMaxRoomFillTiles,
                                kMaxRoomFillRadius, false, outCapped);
}

void setCapWarningIfCapped(FillPlan &out) {
  if (out.capped) {
    out.capWarning =
        "Room fill stopped at the safety limit (4,096 tiles / 128-tile radius).";
  }
}

} // namespace

bool RoomOverlayFillStrategy::supports(
    const ::MapEditor::Brushes::IBrush &brush) const noexcept {
  const auto type = brush.getType();
  return type == ::MapEditor::Brushes::BrushType::House ||
         type == ::MapEditor::Brushes::BrushType::Flag || type == ::MapEditor::Brushes::BrushType::Zone;
}

uint32_t roomOverlayColorArgb(const ::MapEditor::Brushes::IBrush &brush,
                              bool eraseMode) noexcept {
  const auto type = brush.getType();
  if (type == ::MapEditor::Brushes::BrushType::House) {
    return eraseMode ? kEraseColorArgb : kHouseFillColorArgb;
  }
  if (type == ::MapEditor::Brushes::BrushType::Flag) {
    const auto &fb = static_cast<const ::MapEditor::Brushes::FlagBrush &>(brush);
    return eraseMode ? kEraseColorArgb : colorForFlag(fb.getFlag());
  }
  if (type == ::MapEditor::Brushes::BrushType::Zone) {
    const auto &zb = static_cast<const ::MapEditor::Brushes::ZoneBrush &>(brush);
    const uint16_t zid = zb.getZoneId();
    if (eraseMode || zid == 0) return kEraseColorArgb;
    const auto c = Domain::TileZoneStoreBase::colorForId(zid);
    return (0x55u << 24) | (static_cast<uint32_t>(c.r) << 16) |
           (static_cast<uint32_t>(c.g) << 8) | static_cast<uint32_t>(c.b);
  }
  return 0u;
}

FillPlan RoomOverlayFillStrategy::plan(
    const FillContext &ctx, const Domain::Position &cursorPos,
    std::span<const Domain::Position> selectionMask) const {
  FillPlan out;
  out.eraseMode = ctx.eraseMode;
  if (!ctx.map || !ctx.brush) {
    return out;
  }
  out.targetBrushName = ctx.brush->getName();

  if (const auto *houseBrush =
          dynamic_cast<const ::MapEditor::Brushes::HouseBrush *>(ctx.brush)) {
    const uint32_t houseId = houseBrush->getHouseId();
    if (houseId == 0 && !ctx.eraseMode) {
      return out;
    }
    const auto candidates = collectTargetPositions(
        ctx, cursorPos, selectionMask, &out.selectionMasked, &out.capped);
    for (const auto &pos : candidates) {
      const auto *tile = ctx.map->getTile(pos);
      if (!tile) {
        continue;
      }
      const bool needsChange =
          ctx.eraseMode
              ? (tile->getHouseId() != 0 &&
                 (houseId == 0 || tile->getHouseId() == houseId))
              : (tile->getHouseId() != houseId);
      if (needsChange) {
        out.affectedPositions.push_back(pos);
      }
    }
    out.valid = !out.affectedPositions.empty();
    if (out.valid) {
      setCapWarningIfCapped(out);
    }
    return out;
  }

  if (const auto *flagBrush =
          dynamic_cast<const ::MapEditor::Brushes::FlagBrush *>(ctx.brush)) {
    const Domain::TileFlag flag = flagBrush->getFlag();
    const auto candidates = collectTargetPositions(
        ctx, cursorPos, selectionMask, &out.selectionMasked, &out.capped);
    for (const auto &pos : candidates) {
      const auto *tile = ctx.map->getTile(pos);
      if (!tile) {
        continue;
      }
      const bool has = tile->hasFlag(flag);
      if (ctx.eraseMode ? has : !has) {
        out.affectedPositions.push_back(pos);
      }
    }
    out.valid = !out.affectedPositions.empty();
    if (out.valid) {
      setCapWarningIfCapped(out);
    }
    return out;
  }

  if (const auto *zoneBrush =
          dynamic_cast<const ::MapEditor::Brushes::ZoneBrush *>(ctx.brush)) {
    if (ctx.map->getFormatProfile().zone_system_id.empty()) {
      return out;
    }
    const uint16_t zid = zoneBrush->getZoneId();
    const bool erasingZone = (zid == 0 || ctx.eraseMode);
    const auto *zstore = ctx.map->getZoneStore();
    const auto candidates = collectTargetPositions(
        ctx, cursorPos, selectionMask, &out.selectionMasked, &out.capped);
    for (const auto &pos : candidates) {
      const bool allowed =
          erasingZone ? (zstore != nullptr) : zoneBrush->canDraw(*ctx.map, pos);
      if (allowed && zoneNeedsChange(zstore, pos, zid, erasingZone)) {
        out.affectedPositions.push_back(pos);
      }
    }
    if (erasingZone) {
      out.eraseMode = true;
    }
    out.valid = !out.affectedPositions.empty();
    if (out.valid) {
      setCapWarningIfCapped(out);
    }
    return out;
  }

  return out;
}

FillApplyResult RoomOverlayFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext &ctx, const FillPlan &plan) const {
  FillApplyResult result;
  if (!plan.valid || !ctx.brush || plan.affectedPositions.empty()) {
    return result;
  }

  ::MapEditor::Brushes::DrawContext drawCtx;
  drawCtx.brushRegistry = ctx.registry;
  drawCtx.brushSettings = const_cast<BrushSettingsService *>(ctx.brushSettings);
  drawCtx.clientData = ctx.clientData;
  drawCtx.ownerBrushId =
      ctx.registry ? ctx.registry->getBrushId(ctx.brush) : ::MapEditor::Brushes::InvalidBrushId;

  const auto type = ctx.brush->getType();
  const auto actionType = plan.eraseMode ? Domain::History::ActionType::Delete
                                         : Domain::History::ActionType::Draw;
  history.beginOperation("Bucket: " + plan.targetBrushName, actionType, nullptr);

  if (type == ::MapEditor::Brushes::BrushType::Zone) {
    history.recordZonePositionsBefore(&map, plan.affectedPositions);
    auto *zoneBrush =
        const_cast<::MapEditor::Brushes::ZoneBrush *>(
            dynamic_cast<const ::MapEditor::Brushes::ZoneBrush *>(ctx.brush));
    if (!zoneBrush) {
      history.cancelOperation();
      return result;
    }
    const uint16_t zid = zoneBrush->getZoneId();
    auto *zstore = map.getZoneStore();
    for (const auto &pos : plan.affectedPositions) {
      auto *tile = map.getTile(pos);
      if (!tile) {
        continue;
      }
      if (!zoneNeedsChange(zstore, pos, zid, plan.eraseMode)) {
        continue;
      }
      if (plan.eraseMode) {
        if (zid == 0 && zstore) {
          const Domain::Position one[1] = {pos};
          zstore->clearPositions(one);
        } else {
          zoneBrush->undraw(map, tile);
        }
      } else {
        zoneBrush->draw(map, tile, drawCtx);
      }
      result.changedPositions.push_back(pos);
    }
    if (result.changedPositions.empty()) {
      history.cancelOperation();
      return result;
    }
    map.markChanged();
    history.endOperation(&map, nullptr);
    result.applied = true;
    result.capped = plan.capped;
    result.affectedTiles = result.changedPositions.size();
    return result;
  }

  if (type == ::MapEditor::Brushes::BrushType::House) {
    auto *houseBrush = const_cast<::MapEditor::Brushes::HouseBrush *>(
        dynamic_cast<const ::MapEditor::Brushes::HouseBrush *>(ctx.brush));
    if (!houseBrush) {
      history.cancelOperation();
      return result;
    }
    std::unordered_set<uint32_t> recordedHouses;
    if (houseBrush->getHouseId() != 0) {
      history.recordHouseBefore(&map, houseBrush->getHouseId());
      recordedHouses.insert(houseBrush->getHouseId());
    }
    for (const auto &pos : plan.affectedPositions) {
      const auto *tile = map.getTile(pos);
      if (tile && tile->getHouseId() != 0 &&
          recordedHouses.insert(tile->getHouseId()).second) {
        history.recordHouseBefore(&map, tile->getHouseId());
      }
      history.recordTileBefore(pos, tile);
    }
    for (const auto &pos : plan.affectedPositions) {
      auto *tile = map.getTile(pos);
      if (!tile) {
        continue;
      }
      if (plan.eraseMode) {
        houseBrush->undraw(map, tile, drawCtx);
      } else {
        houseBrush->draw(map, tile, drawCtx);
      }
      result.changedPositions.push_back(pos);
    }
  } else if (type == ::MapEditor::Brushes::BrushType::Flag) {
    auto *flagBrush = const_cast<::MapEditor::Brushes::FlagBrush *>(
        dynamic_cast<const ::MapEditor::Brushes::FlagBrush *>(ctx.brush));
    if (!flagBrush) {
      history.cancelOperation();
      return result;
    }
    for (const auto &pos : plan.affectedPositions) {
      history.recordTileBefore(pos, map.getTile(pos));
    }
    for (const auto &pos : plan.affectedPositions) {
      auto *tile = map.getTile(pos);
      if (!tile) {
        continue;
      }
      if (plan.eraseMode) {
        flagBrush->undraw(map, tile);
      } else {
        flagBrush->draw(map, tile, drawCtx);
      }
      result.changedPositions.push_back(pos);
    }
  }

  if (result.changedPositions.empty()) {
    history.cancelOperation();
    return result;
  }
  map.markChanged();
  history.endOperation(&map, nullptr);
  result.applied = true;
  result.capped = plan.capped;
  result.affectedTiles = result.changedPositions.size();
  return result;
}

FillApplyResult RoomOverlayFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext &ctx, FillPlan &&plan) const {
  return apply(map, history, ctx, static_cast<const FillPlan &>(plan));
}

} // namespace MapEditor::Services::Map::Fill
