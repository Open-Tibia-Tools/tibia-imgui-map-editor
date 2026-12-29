#include "ScatterEraseFillStrategies.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Core/BrushId.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <random>
#include <unordered_set>

namespace MapEditor::Services::Map::Fill {

namespace {
constexpr size_t kMaxDoodadFillTiles = 1024;
constexpr size_t kMaxDoodadMaskTiles = 2048;
constexpr int32_t kMaxDoodadRadius = 64;
constexpr size_t kMaxEraserFillTiles = 4096;
constexpr int32_t kMaxEraserRadius = 128;

[[nodiscard]] std::vector<Domain::Position>
collectEraserRegion(const Domain::ChunkedMap &map,
                    const ::MapEditor::Brushes::DrawContext &drawCtx,
                    const Domain::Position &startPos, bool superErase,
                    uint32_t *outMatchItemId, bool *outMatchGround,
                    bool *outCapped) {
  if (outCapped) {
    *outCapped = false;
  }
  if (outMatchItemId) {
    *outMatchItemId = 0;
  }
  if (outMatchGround) {
    *outMatchGround = false;
  }
  if (!withinMapBounds(map, startPos.x, startPos.y, startPos.z)) {
    return {};
  }
  const auto *startTile = map.getTile(startPos);
  if (!startTile) {
    return {};
  }

  const bool leaveUnique =
      drawCtx.brushSettings ? drawCtx.brushSettings->getEraserLeaveUniqueItems()
                            : true;
  uint32_t matchItemId = 0;
  bool matchGround = false;
  if (!resolveTopEraserTarget(startTile, drawCtx.brushRegistry, leaveUnique,
                              superErase, matchItemId, matchGround)) {
    return {};
  }
  if (outMatchItemId) {
    *outMatchItemId = matchItemId;
  }
  if (outMatchGround) {
    *outMatchGround = matchGround;
  }

  auto tileMatches = [&](const Domain::Tile *t) -> bool {
    if (!t) {
      return false;
    }
    if (matchGround) {
      return t->hasGround() && t->getGround()->getServerId() == matchItemId &&
             !(leaveUnique && t->getGround()->hasSpecialAttributes());
    }
    for (const auto &item : t->getItems()) {
      if (item && item->getServerId() == matchItemId &&
          !(leaveUnique && item->hasSpecialAttributes())) {
        return true;
      }
    }
    return false;
  };

  return collectBoundedCardinalRegion(map, startPos, kMaxEraserFillTiles,
                                      kMaxEraserRadius, tileMatches, outCapped);
}

} // namespace

bool resolveTopEraserTarget(
    const Domain::Tile *tile,
    const ::MapEditor::Brushes::BrushRegistry *registry, bool leaveUnique,
    bool superErase, uint32_t &outItemId, bool &outIsGround) {
  outItemId = 0;
  outIsGround = false;
  if (!tile) return false;
  const auto &items = tile->getItems();
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    if (!*it) continue;
    if (leaveUnique && (*it)->hasSpecialAttributes()) continue;
    if (!superErase && leaveUnique && registry &&
        registry->isRegisteredBorderItem(static_cast<uint16_t>((*it)->getServerId()))) {
      continue;
    }
    outItemId = (*it)->getServerId();
    return true;
  }
  if (superErase && tile->hasGround() &&
      !(leaveUnique && tile->getGround()->hasSpecialAttributes())) {
    outItemId = tile->getGround()->getServerId();
    outIsGround = true;
    return true;
  }
  return false;
}

bool DoodadFillStrategy::supports(const ::MapEditor::Brushes::IBrush &brush) const noexcept {
  return brush.getType() == ::MapEditor::Brushes::BrushType::Doodad;
}

FillPlan DoodadFillStrategy::plan(
    const FillContext &ctx, const Domain::Position &cursorPos,
    std::span<const Domain::Position> selectionMask) const {
  FillPlan out;
  const uint32_t effectiveSeed = ctx.seed != 0u ? ctx.seed : 1u;
  out.eraseMode = ctx.eraseMode;
  if (!ctx.map || !ctx.brush || !ctx.registry) {
    return out;
  }
  const auto *doodadBrush =
      ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::DoodadBrush>(
          ctx.brush);
  if (!doodadBrush) {
    return out;
  }
  out.targetBrushName = doodadBrush->getName();

  std::vector<Domain::Position> targets;
  if (!selectionMask.empty()) {
    out.selectionMasked = true;
    const auto normalized = normalizeSelectionMask(selectionMask);
    if (!isCursorInsideSelectionMask(cursorPos, normalized)) {
      return out;
    }
    for (const auto &p : normalized) {
      if (!withinMapBounds(*ctx.map, p.x, p.y, p.z)) {
        continue;
      }
      const auto *tile = ctx.map->getTile(p);
      if (!tile || !tile->hasGround() ||
          isWallOrDoorTile(*tile, ctx.registry, ctx.clientData)) {
        continue;
      }
      if (targets.size() >= kMaxDoodadMaskTiles) {
        out.capped = true;
        break;
      }
      targets.push_back(p);
    }
  } else {
    targets = collectRoomFloorRegion(
        *ctx.map, ctx.registry, ctx.clientData, cursorPos, kMaxDoodadFillTiles,
        kMaxDoodadRadius, true, &out.capped);
  }

  if (targets.empty()) {
    return out;
  }

  // Clone targets + 1-tile halo for redo-border awareness.
  const auto cloneHalo = gatherChebyshevHalo(*ctx.map, targets, 1);
  Domain::ChunkedMap scratch;
  std::unordered_set<Domain::Position> clonedSet(cloneHalo.begin(),
                                                 cloneHalo.end());
  for (const auto &hp : cloneHalo) {
    if (const auto *existing = ctx.map->getTile(hp)) {
      scratch.setTile(hp, existing->clone());
    }
  }

  BrushSettingsService singleTileSettings;
  singleTileSettings.setExactBrushSize(true);
  singleTileSettings.setBrushSizeAxes(1, 1);
  singleTileSettings.setAutoBorder(ctx.autoBorder);
  const bool useCustomThick =
      ctx.brushSettings && ctx.brushSettings->getUseCustomThickness();
  if (useCustomThick) {
    singleTileSettings.setUseCustomThickness(true);
    singleTileSettings.setCustomThicknessMod(
        ctx.brushSettings->getCustomThicknessMod());
  }

  uint32_t baseSeed = effectiveSeed;
  Utils::mixSeed(baseSeed, doodadBrush->getName());
  const float effectiveThickness =
      useCustomThick
          ? std::clamp(ctx.brushSettings->getCustomThicknessMod(), 0.0f, 1.0f)
          : std::clamp(doodadBrush->getThickness(), 0.0f, 1.0f);
  const bool explicitZeroThickness =
      !ctx.eraseMode && effectiveThickness <= 0.0f &&
      (useCustomThick || doodadBrush->getThicknessDenominator() > 0);
  if (explicitZeroThickness) {
    return out;
  }
  const size_t preferredVar = doodadBrush->getVariation();

  ::MapEditor::Brushes::DrawContext drawCtx;
  drawCtx.brushRegistry = ctx.registry;
  drawCtx.brushSettings = &singleTileSettings;
  drawCtx.clientData = ctx.clientData;
  drawCtx.ownerBrushId = ctx.registry->getBrushId(doodadBrush);
  drawCtx.variation = static_cast<int>(preferredVar);
  drawCtx.experimentalConfig = ctx.experimentalConfig;

  std::unordered_set<Domain::Position> targetSet(targets.begin(),
                                                 targets.end());
  std::unordered_set<Domain::Position> touchedPositions;

  for (const auto &pos : targets) {
    uint32_t tileSeed = baseSeed;
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(pos.x));
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(pos.y));
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(pos.z));
    std::mt19937 tileRng(tileSeed);

    auto *tile = scratch.getTile(pos);
    if (!tile) {
      continue;
    }
    if (ctx.eraseMode) {
      if (tile->removeItemsIf([doodadBrush](const Domain::Item *item) {
            return doodadBrush->ownsItem(item);
          }) > 0) {
        tile->markDirty();
        touchedPositions.insert(pos);
      }
      continue;
    }

    if (effectiveThickness > 0.0f && effectiveThickness < 1.0f) {
      std::uniform_real_distribution<float> dist(0.0f, 1.0f);
      if (dist(tileRng) > effectiveThickness) {
        continue;
      }
    }

    const size_t tileVar =
        doodadBrush->selectWeightedVariantIndex(tileRng).value_or(preferredVar);
    const auto placementPlan = doodadBrush->buildPlacementPlan(
        pos, &singleTileSettings, tileVar, &scratch, false, tileSeed);
    if (placementPlan.layout.empty()) {
      continue;
    }
    // Never spill composite tiles outside targetSet (walls / outside mask).
    bool fitsInTargets = true;
    for (const auto &lt : placementPlan.layout) {
      const Domain::Position absPos{
          pos.x + lt.relativePosition.x, pos.y + lt.relativePosition.y,
          static_cast<int16_t>(pos.z + lt.relativePosition.z)};
      if (!targetSet.contains(absPos)) {
        fitsInTargets = false;
        break;
      }
    }
    if (!fitsInTargets) {
      continue;
    }
    drawCtx.rng = &tileRng;
    doodadBrush->applyPlacementPlan(scratch, pos, placementPlan, drawCtx);
    for (const auto &lt : placementPlan.layout) {
      touchedPositions.insert({pos.x + lt.relativePosition.x,
                               pos.y + lt.relativePosition.y,
                               static_cast<int16_t>(pos.z + lt.relativePosition.z)});
    }
    if (ctx.autoBorder) {
      for (const auto &ap : placementPlan.affectedPositions) {
        if (clonedSet.contains(ap)) {
          touchedPositions.insert(ap);
        }
      }
    }
  }

  std::vector<Domain::Position> sortedTouched(touchedPositions.begin(),
                                              touchedPositions.end());
  std::sort(sortedTouched.begin(), sortedTouched.end());
  for (const auto &pos : sortedTouched) {
    const auto *before = ctx.map->getTile(pos);
    const auto *after = scratch.getTile(pos);
    const bool differs =
        (before == nullptr) != (after == nullptr) ||
        (before && after && !before->hasSameState(after));
    if (differs) {
      out.diffs.push_back(
          {.position = pos, .after = after ? after->clone() : nullptr});
      out.affectedPositions.push_back(pos);
    }
  }

  out.valid = !out.diffs.empty();
  if (out.valid && out.capped) {
    out.capWarning = "Scatter fill stopped at the safety tile limit.";
  }
  return out;
}

FillApplyResult DoodadFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, const FillPlan &plan) const {
  return applyTileDiffFillPlan(map, history,
                               "Scatter Fill: " + plan.targetBrushName, plan);
}

FillApplyResult DoodadFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, FillPlan &&plan) const {
  const std::string opName = "Scatter Fill: " + plan.targetBrushName;
  return applyTileDiffFillPlan(map, history, opName, std::move(plan));
}

bool EraserFillStrategy::supports(const ::MapEditor::Brushes::IBrush &brush) const noexcept {
  return brush.getType() == ::MapEditor::Brushes::BrushType::Eraser;
}

FillPlan EraserFillStrategy::plan(
    const FillContext &ctx, const Domain::Position &cursorPos,
    std::span<const Domain::Position> selectionMask) const {
  FillPlan out;
  out.eraseMode = true;
  out.superErase = ctx.eraseMode;
  if (!ctx.map || !ctx.brush) {
    return out;
  }
  const auto *eraserBrush =
      ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::EraserBrush>(
          ctx.brush);
  if (!eraserBrush) {
    return out;
  }
  out.targetBrushName = eraserBrush->getName();

  ::MapEditor::Brushes::DrawContext drawCtx;
  drawCtx.brushRegistry = ctx.registry;
  drawCtx.brushSettings = ctx.brushSettings;
  drawCtx.clientData = ctx.clientData;
  const bool leaveUnique =
      drawCtx.brushSettings ? drawCtx.brushSettings->getEraserLeaveUniqueItems()
                            : true;

  uint32_t matchItemId = 0;
  bool matchGround = false;
  std::vector<Domain::Position> targets;
  if (!selectionMask.empty()) {
    out.selectionMasked = true;
    const auto normalized = normalizeSelectionMask(selectionMask);
    if (!isCursorInsideSelectionMask(cursorPos, normalized)) {
      return out;
    }
    for (const auto &p : normalized) {
      if (!withinMapBounds(*ctx.map, p.x, p.y, p.z) || !ctx.map->getTile(p)) {
        continue;
      }
      if (targets.size() >= kMaxEraserFillTiles) {
        out.capped = true;
        break;
      }
      targets.push_back(p);
    }
  } else {
    targets = collectEraserRegion(*ctx.map, drawCtx, cursorPos, ctx.eraseMode,
                                  &matchItemId, &matchGround, &out.capped);
  }

  if (targets.empty()) {
    return out;
  }

  for (const auto &pos : targets) {
    const auto *before = ctx.map->getTile(pos);
    if (!before) {
      continue;
    }
    auto after = before->clone();
    bool erased = false;
    if (out.selectionMasked) {
      erased = eraserBrush->applyErase(*after, drawCtx, ctx.eraseMode);
    } else if (matchGround) {
      if (after->hasGround() && after->getGround()->getServerId() == matchItemId &&
          !(leaveUnique && after->getGround()->hasSpecialAttributes())) {
        after->removeGround();
        after->setGroundBrushId(Core::InvalidBrushId);
        after->setOptionalBorder(false);
        after->setOptionalBorderBrushId(Core::InvalidBrushId);
        after->markDirty();
        erased = true;
      }
    } else {
      erased = after->removeItemsIf([&](const Domain::Item *item) {
                 return item && item->getServerId() == matchItemId &&
                        !(leaveUnique && item->hasSpecialAttributes());
               }) > 0;
      if (erased) {
        after->markDirty();
      }
    }
    if (erased && !before->hasSameState(after.get())) {
      out.diffs.push_back({.position = pos, .after = std::move(after)});
      out.affectedPositions.push_back(pos);
    }
  }

  out.valid = !out.diffs.empty();
  if (out.valid && out.capped) {
    out.capWarning =
        "Eraser fill stopped at the safety limit (4,096 tiles / 128-tile radius).";
  }
  return out;
}

FillApplyResult EraserFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, const FillPlan &plan) const {
  return applyTileDiffFillPlan(map, history,
                               plan.superErase ? "Bucket Super-Erase"
                                               : "Bucket Erase",
                               plan);
}

FillApplyResult EraserFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, FillPlan &&plan) const {
  const std::string opName =
      plan.superErase ? "Bucket Super-Erase" : "Bucket Erase";
  return applyTileDiffFillPlan(map, history, opName, std::move(plan));
}

} // namespace MapEditor::Services::Map::Fill
