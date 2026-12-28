#include "AutoborderBrushPreviewProvider.h"

#include "Brushes/BrushFloorBelowOps.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Core/BrushId.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "PreviewInternalHelpers.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/StructureBarrierFilter.h"
#include "Services/BrushSettingsService.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <random>
#include <set>
#include <vector>

namespace MapEditor::Services::Preview {

namespace {

void cloneTileIfMissing(Domain::ChunkedMap &scratchMap,
                        const Domain::ChunkedMap &sourceMap,
                        const Domain::Position &pos) {
  if (!scratchMap.getTile(pos)) {
    if (const auto *src = sourceMap.getTile(pos)) {
      scratchMap.setTile(pos, src->clone());
    }
  }
}

void cloneNeighborhood3x3(Domain::ChunkedMap &scratchMap,
                          const Domain::ChunkedMap &sourceMap,
                          const Domain::Position &center) {
  for (int32_t dy = -1; dy <= 1; ++dy) {
    for (int32_t dx = -1; dx <= 1; ++dx) {
      cloneTileIfMissing(scratchMap, sourceMap,
                         {center.x + dx, center.y + dy, center.z});
    }
  }
}

void applyDirectDrawOnTile(const Brushes::IBrush &brush, Domain::Tile &tile,
                           const Brushes::DrawContext &ctx) {
  switch (brush.getType()) {
  case Brushes::BrushType::Ground:
    if (const auto *gb = Brushes::asBrush<Brushes::GroundBrush>(&brush)) {
      gb->placeGroundTile(tile, ctx);
    }
    break;
  case Brushes::BrushType::Wall:
    if (const auto *wb = Brushes::asBrush<Brushes::WallBrush>(&brush)) {
      wb->placeWallTile(tile, ctx);
    }
    break;
  case Brushes::BrushType::WallDecoration:
    if (const auto *wd =
            Brushes::asBrush<Brushes::WallDecorationBrush>(&brush)) {
      wd->applyToTile(tile, ctx);
    }
    break;
  case Brushes::BrushType::Carpet:
    if (const auto *cb = Brushes::asBrush<Brushes::CarpetBrush>(&brush)) {
      if (Brushes::CarpetBrush::isEffectiveStackMode(ctx)) {
        cb->placeStackedTile(tile, ctx);
      } else {
        cb->placeCenterTile(tile, ctx);
      }
    }
    break;
  case Brushes::BrushType::Table:
    if (const auto *tb = Brushes::asBrush<Brushes::TableBrush>(&brush)) {
      tb->placeAloneTile(tile, ctx);
    }
    break;
  case Brushes::BrushType::Border:
    if (const auto *bb = Brushes::asBrush<Brushes::BorderBrush>(&brush)) {
      bb->placeTile(tile, ctx);
    }
    break;
  case Brushes::BrushType::OptionalBorder:
    if (const auto *ob =
            Brushes::asBrush<Brushes::OptionalBorderBrush>(&brush)) {
      ob->applyToTile(tile, ctx.ownerBrushId);
    }
    break;
  case Brushes::BrushType::Eraser:
    if (const auto *eb = Brushes::asBrush<Brushes::EraserBrush>(&brush)) {
      eb->applyErase(tile, ctx, false);
    }
    break;
  default:
    break;
  }
}

void applyDirectUndrawOnTile(const Brushes::IBrush &brush, Domain::Tile &tile,
                             const Brushes::DrawContext &ctx) {
  switch (brush.getType()) {
  case Brushes::BrushType::Ground:
    if (const auto *gb = Brushes::asBrush<Brushes::GroundBrush>(&brush)) {
      gb->eraseFromTile(tile);
    }
    break;
  case Brushes::BrushType::Wall:
    if (const auto *wb = Brushes::asBrush<Brushes::WallBrush>(&brush)) {
      wb->eraseFromTile(tile);
    }
    break;
  case Brushes::BrushType::WallDecoration:
    if (const auto *wd =
            Brushes::asBrush<Brushes::WallDecorationBrush>(&brush)) {
      wd->removeFromTile(tile);
    }
    break;
  case Brushes::BrushType::Carpet:
    if (const auto *cb = Brushes::asBrush<Brushes::CarpetBrush>(&brush)) {
      cb->eraseForContext(tile, ctx);
    }
    break;
  case Brushes::BrushType::Table:
    if (const auto *tb = Brushes::asBrush<Brushes::TableBrush>(&brush)) {
      tb->eraseFromTile(tile);
    }
    break;
  case Brushes::BrushType::Border:
    if (const auto *bb = Brushes::asBrush<Brushes::BorderBrush>(&brush)) {
      bb->eraseFromTile(tile);
    }
    break;
  case Brushes::BrushType::OptionalBorder:
    if (const auto *ob =
            Brushes::asBrush<Brushes::OptionalBorderBrush>(&brush)) {
      ob->removeFromTile(tile);
    }
    break;
  case Brushes::BrushType::Eraser:
    if (const auto *eb = Brushes::asBrush<Brushes::EraserBrush>(&brush)) {
      eb->applyErase(tile, ctx, true);
    }
    break;
  default:
    break;
  }
}

} // namespace

void AutoborderBrushPreviewProvider::appendTileItems(
    PreviewTileData &previewTile, const Domain::Tile &tile) {
  if (const auto *ground = tile.getGround()) {
    previewTile.addItem(ground->getServerId(), ground->getCount());
  }
  for (const auto &item : tile.getItems()) {
    if (item) {
      previewTile.addItem(item->getServerId(), item->getCount());
    }
  }
}

void AutoborderBrushPreviewProvider::appendClassifiedTileItems(
    PreviewTileData &previewTile, const Domain::Tile &afterTile,
    const Domain::Tile *beforeTile, bool inFootprint, bool isErase) const {
  previewTile.is_primary_footprint = inFootprint;

  const PreviewItemRole unchangedRole =
      isErase ? PreviewItemRole::Surviving : PreviewItemRole::ContextExisting;
  const PreviewItemRole changedRole =
      isErase ? PreviewItemRole::AutoBorderDelta
              : (inFootprint ? PreviewItemRole::Primary
                             : PreviewItemRole::AutoBorderDelta);
  const size_t startItemIdx = previewTile.items.size();
  const bool isValidGroundFootprint =
      !isErase && inFootprint && !previewTile.is_invalid &&
      brush_ != nullptr && brush_->getType() == Brushes::BrushType::Ground;
  const Domain::Item *afterGround = afterTile.getGround();
  const Domain::Item *beforeGround =
      beforeTile ? beforeTile->getGround() : nullptr;
  if (afterGround) {
    const bool sameGround =
        beforeGround != nullptr &&
        beforeGround->getServerId() == afterGround->getServerId() &&
        beforeGround->getSubtype() == afterGround->getSubtype();
    previewTile.addItem(afterGround->getServerId(), afterGround->getCount(),
                        0.0f, std::nullopt,
                        !sameGround ? changedRole : unchangedRole);
  } else if (beforeGround != nullptr) {
    const uint16_t bsub = static_cast<uint16_t>(beforeGround->getSubtype());
    previewTile.addRemovedItem(beforeGround->getServerId(), bsub, bsub);
  }

  struct BeforeKey {
    const Domain::Item *item = nullptr;
    uint32_t serverId = 0;
    uint16_t subtype = 0;
    bool matched = false;
  };
  std::array<BeforeKey, 32> stackBefore{};
  std::vector<BeforeKey> heapBefore;
  BeforeKey *beforeKeys = stackBefore.data();
  size_t beforeCount = 0;
  if (beforeTile) {
    const auto &bItems = beforeTile->getItems();
    if (bItems.size() > stackBefore.size()) {
      heapBefore.resize(bItems.size());
      beforeKeys = heapBefore.data();
    }
    for (const auto &bi : bItems) {
      if (bi) {
        beforeKeys[beforeCount++] = {
            bi.get(), bi->getServerId(), static_cast<uint16_t>(bi->getSubtype()),
            false};
      }
    }
  }

  const auto &afterItems = afterTile.getItems();
  std::array<uint8_t, 32> stackAfterMatched{};
  std::vector<uint8_t> heapAfterMatched;
  uint8_t *afterMatched = stackAfterMatched.data();
  if (afterItems.size() > stackAfterMatched.size()) {
    heapAfterMatched.assign(afterItems.size(), 0u);
    afterMatched = heapAfterMatched.data();
  }
  bool hasAddedDelta = false;
  for (size_t idx = 0; idx < afterItems.size(); ++idx) {
    const auto &item = afterItems[idx];
    if (!item) continue;
    const uint32_t sid = item->getServerId();
    const uint16_t sub = static_cast<uint16_t>(item->getSubtype());
    bool matchedBefore = false;
    for (size_t i = 0; i < beforeCount; ++i) {
      if (!beforeKeys[i].matched && beforeKeys[i].serverId == sid &&
          beforeKeys[i].subtype == sub) {
        beforeKeys[i].matched = true;
        matchedBefore = true;
        break;
      }
    }
    afterMatched[idx] = matchedBefore ? 1u : 0u;
    if (!matchedBefore) hasAddedDelta = true;
  }

  if (beforeTile != nullptr) {
    const bool isAlignedMorph =
        hasAddedDelta && brush_ != nullptr &&
        (brush_->getType() == Brushes::BrushType::Wall ||
         brush_->getType() == Brushes::BrushType::Table ||
         brush_->getType() == Brushes::BrushType::Carpet);
    for (size_t i = 0; i < beforeCount; ++i) {
      if (beforeKeys[i].matched || !beforeKeys[i].item) continue;
      if (isAlignedMorph && brush_->ownsItem(beforeKeys[i].item)) continue;
      const uint16_t bsub =
          static_cast<uint16_t>(beforeKeys[i].item->getSubtype());
      previewTile.addRemovedItem(beforeKeys[i].serverId, bsub, bsub);
    }
  }

  for (size_t idx = 0; idx < afterItems.size(); ++idx) {
    const auto &item = afterItems[idx];
    if (!item) continue;
    PreviewItemRole itemRole = unchangedRole;
    if (afterMatched[idx] == 0u) {
      itemRole = (isValidGroundFootprint && !brush_->ownsItem(item.get()))
                     ? PreviewItemRole::AutoBorderDelta
                     : changedRole;
    }
    previewTile.addItem(item->getServerId(), item->getCount(), 0.0f,
                        std::nullopt, itemRole);
  }

  if (brush_ != nullptr && brush_->getType() == Brushes::BrushType::Carpet) {
    bool hasCarpetTarget = !previewTile.removed_items.empty();
    for (size_t i = startItemIdx;
         !hasCarpetTarget && i < previewTile.items.size(); ++i) {
      const auto r = previewTile.items[i].role;
      hasCarpetTarget = (r == PreviewItemRole::Primary ||
                         r == PreviewItemRole::AutoBorderDelta ||
                         r == PreviewItemRole::Doomed);
    }
    if (hasCarpetTarget) {
      previewTile.use_closed_outer_silhouette = true;
    }
  }
}

void AutoborderBrushPreviewProvider::applyNoOpFootprintFallbackIfUnchanged()
    const {
  if (!brush_ || !map_ || tiles_.empty()) {
    return;
  }

  for (const auto &pt : tiles_) {
    if (!pt.removed_items.empty() || pt.is_invalid || pt.zone_color != 0u ||
        pt.is_erase_preview || pt.is_erase_footprint) {
      return;
    }
    for (const auto &item : pt.items) {
      if (item.role == PreviewItemRole::Primary ||
          item.role == PreviewItemRole::AutoBorderDelta ||
          item.role == PreviewItemRole::Doomed) {
        return;
      }
    }
  }

  const auto brushType = brush_->getType();
  const bool isOptBorder = (brushType == Brushes::BrushType::OptionalBorder);
  const bool isGround = (brushType == Brushes::BrushType::Ground);
  const bool isCarpet = (brushType == Brushes::BrushType::Carpet);

  auto isOwnedTarget = [&](const Domain::Item *domItem) -> bool {
    if (!domItem) {
      return false;
    }
    if (brush_->ownsItem(domItem)) {
      return true;
    }
    if (isOptBorder && registry_) {
      return registry_->isOptionalBorderItem(
          static_cast<uint16_t>(domItem->getServerId()));
    }
    return false;
  };

  for (auto &pt : tiles_) {
    if (!pt.is_primary_footprint || pt.is_invalid || pt.items.empty()) {
      continue;
    }
    const Domain::Position worldPos{
        anchor_.x + pt.relativePosition.x, anchor_.y + pt.relativePosition.y,
        static_cast<int16_t>(anchor_.z + pt.relativePosition.z)};
    const Domain::Tile *beforeTile = map_->getTile(worldPos);
    if (!beforeTile) {
      continue;
    }

    auto isGroundSlot = [&](uint32_t sid, const Domain::Item *g) noexcept {
      if (g && g->getType()) {
        return g->getType()->isGround();
      }
      if (clientData_) {
        if (const auto *type = clientData_->getItemTypeByServerId(sid)) {
          return type->isGround();
        }
      }
      return true;
    };

    bool promotedAny = false;
    size_t itemStart = 0;
    const Domain::Item *beforeGround = beforeTile->getGround();
    if (beforeGround && pt.items[0].itemId == beforeGround->getServerId() &&
        pt.items[0].subtype == beforeGround->getCount() &&
        isGroundSlot(pt.items[0].itemId, beforeGround)) {
      if (isOwnedTarget(beforeGround)) {
        pt.items[0].role = PreviewItemRole::Primary;
        promotedAny = true;
      }
      itemStart = 1;
    }
    const auto &beforeItems = beforeTile->getItems();
    std::array<uint8_t, 32> stackConsumed{};
    std::vector<uint8_t> heapConsumed;
    uint8_t *consumed = stackConsumed.data();
    if (beforeItems.size() > stackConsumed.size()) {
      heapConsumed.assign(beforeItems.size(), 0u);
      consumed = heapConsumed.data();
    }
    for (size_t i = itemStart; i < pt.items.size(); ++i) {
      for (size_t bi = 0; bi < beforeItems.size(); ++bi) {
        const auto &item = beforeItems[bi];
        if (!item || consumed[bi] != 0u) {
          continue;
        }
        if (item->getServerId() == pt.items[i].itemId &&
            item->getCount() == pt.items[i].subtype) {
          consumed[bi] = 1u;
          if (isOwnedTarget(item.get())) {
            pt.items[i].role = PreviewItemRole::Primary;
            promotedAny = true;
          }
          break;
        }
      }
    }
    if (!promotedAny && isGround && beforeGround && itemStart == 1u) {
      pt.items[0].role = PreviewItemRole::Primary;
      promotedAny = true;
    }
    if (promotedAny && isCarpet) {
      pt.use_closed_outer_silhouette = true;
    }
  }
}

void AutoborderBrushPreviewProvider::buildFloorBelowPreview(
    const std::vector<Domain::Position> &positions,
    const Autoborder::AutoborderExperimentalConfig *expCfg) const {
  if (!brush_ || !map_ || !brushSettings_ ||
      anchor_.z >= Config::Map::MAX_FLOOR) {
    return;
  }

  const int32_t maxW = static_cast<int32_t>(map_->getWidth());
  const int32_t maxH = static_cast<int32_t>(map_->getHeight());
  auto inBounds = [maxW, maxH](const Domain::Position &p) noexcept -> bool {
    return maxW > 0 && maxH > 0 && p.z >= Config::Map::MIN_FLOOR &&
           p.z <= Config::Map::MAX_FLOOR && p.x >= 0 && p.y >= 0 &&
           p.x < maxW && p.y < maxH;
  };
  const int ox = std::clamp(brushSettings_->getFloorBelowOffsetX(), -1, 1);
  const int oy = std::clamp(brushSettings_->getFloorBelowOffsetY(), -1, 1);

  std::vector<Domain::Position> currentPositions;
  currentPositions.reserve(positions.size());
  std::set<Domain::Position> belowSet;
  for (const auto &pos : positions) {
    if (!inBounds(pos) || pos.z >= Config::Map::MAX_FLOOR) continue;
    const Domain::Position target{pos.x + ox, pos.y + oy,
                                  static_cast<int16_t>(pos.z + 1)};
    if (!inBounds(target)) continue;
    currentPositions.push_back(pos);
    belowSet.insert(target);
  }
  if (belowSet.empty()) return;
  const std::vector<Domain::Position> belowPositions(belowSet.begin(),
                                                     belowSet.end());

  tiles_.reserve(currentPositions.size() + belowPositions.size());
  for (const auto &pos : currentPositions) {
    PreviewTileData punchTile(pos.x - anchor_.x, pos.y - anchor_.y, 0);
    punchTile.is_floor_below_punch = true;
    bounds_.expand(punchTile.relativePosition);
    tiles_.push_back(std::move(punchTile));
  }
  const auto *gb = Brushes::asBrush<Brushes::GroundBrush>(brush_);
  if (!gb) return;

  Autoborder::AutoborderExperimentalConfig floorBelowExpCfg;
  if (expCfg) {
    floorBelowExpCfg = *expCfg;
    floorBelowExpCfg.enable_edge_feathering = false;
    floorBelowExpCfg.enable_border_art = false;
  }

  ::MapEditor::Brushes::DrawContext localCtx;
  localCtx.modifiers = modifiers_;
  localCtx.forcePlace = ::MapEditor::Brushes::Modifiers::isForcePlace(modifiers_);
  localCtx.brushSettings = brushSettings_;
  localCtx.brushRegistry = registry_;
  localCtx.clientData = clientData_;
  localCtx.experimentalConfig = expCfg ? &floorBelowExpCfg : nullptr;
  localCtx.activeStrokeBrush = brush_;
  localCtx.ownerBrushId =
      registry_ ? registry_->getBrushId(brush_) : Core::InvalidBrushId;
  std::mt19937 localRng(::MapEditor::Brushes::buildFloorBelowRngSeed(
      *brush_, localCtx, belowPositions, currentSeedValue()));
  localCtx.rng = &localRng;

  const bool autoBorder =
      brushSettings_->getAutoBorder() && brushSettings_->getPreviewBorder();
  std::set<Domain::Position> belowTargets = belowSet;
  Domain::ChunkedMap scratchMap;
  if (autoBorder) {
    for (const auto &p : belowPositions) {
      for (int32_t dy = -1; dy <= 1; ++dy) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
          if (const Domain::Position n{p.x + dx, p.y + dy, p.z}; inBounds(n)) {
            belowTargets.insert(n);
          }
        }
      }
    }
    for (const auto &p : belowTargets) {
      cloneNeighborhood3x3(scratchMap, *map_, p);
    }
  } else {
    for (const auto &p : belowPositions) {
      cloneTileIfMissing(scratchMap, *map_, p);
    }
  }

  for (const auto &bpos : belowPositions) {
    Domain::Tile *tile = scratchMap.getOrCreateTile(bpos);
    if (!tile) continue;
    if (autoBorder && registry_) {
      tile->removeItemsIf([this](const Domain::Item *item) {
        return item && registry_->isRegisteredBorderItem(
                           static_cast<uint16_t>(item->getServerId()));
      });
    }
    gb->placeGroundTile(*tile, localCtx);
  }
  if (autoBorder) {
    localCtx.autoApplyOptionalBorder =
        brushSettings_->getAlwaysApplyOptionalBorder();
    for (const auto &p : belowTargets) gb->rebuildTile(scratchMap, p, localCtx);
  }

  for (const auto &p : belowTargets) {
    const Domain::Tile *after = scratchMap.getTile(p);
    const Domain::Tile *before = map_->getTile(p);
    const bool inBelowFootprint = belowSet.contains(p);
    if (!after) {
      if (inBelowFootprint || !before) continue;
      PreviewTileData pt(p.x - anchor_.x, p.y - anchor_.y,
                         static_cast<int16_t>(p.z - anchor_.z));
      pt.is_primary_footprint = false;
      pt.replace_map_hooks = true;
      appendAllBeforeItemsAsRemoved(pt, *before);
      if (!pt.empty()) {
        bounds_.expand(pt.relativePosition);
        tiles_.push_back(std::move(pt));
      }
      continue;
    }
    if (!inBelowFootprint && before && before->hasSameState(after)) continue;
    PreviewTileData pt(p.x - anchor_.x, p.y - anchor_.y,
                       static_cast<int16_t>(p.z - anchor_.z));
    pt.is_primary_footprint = inBelowFootprint;
    appendClassifiedTileItems(pt, *after, before, inBelowFootprint, false);
    pt.replace_map_hooks = true;
    if (!pt.empty()) {
      bounds_.expand(pt.relativePosition);
      tiles_.push_back(std::move(pt));
    }
  }
  applyNoOpFootprintFallbackIfUnchanged();
}

void AutoborderBrushPreviewProvider::buildDirectDrawPreview(
    const Autoborder::PlacementIntent &intent, bool isCtrlErase) const {
  const uint32_t currentSeed = currentSeedValue();
  uint32_t seed = currentSeed != 0u ? currentSeed : Utils::kFnvOffsetBasis;
  Utils::mixSeed(seed, brush_->getName());
  Utils::mixSeed(seed, static_cast<uint32_t>(brush_->getType()));
  Utils::mixSeed(seed, intent.context.modifiers);
  for (const auto &pos : intent.positions) {
    Utils::mixSeed(seed, static_cast<uint32_t>(pos.x));
    Utils::mixSeed(seed, static_cast<uint32_t>(pos.y));
    Utils::mixSeed(seed, static_cast<uint32_t>(pos.z));
  }
  std::mt19937 localRng(seed);
  Autoborder::PlacementIntent localIntent = intent;
  localIntent.context.rng = &localRng;
  if (!isCtrlErase &&
      (brush_->getType() == Brushes::BrushType::Ground ||
       brush_->getType() == Brushes::BrushType::Carpet ||
       brush_->getType() == Brushes::BrushType::Border) &&
      (localIntent.context.protectWalls ||
       localIntent.context.protectMountains)) {
    localIntent.positions = Autoborder::filterProtectedPositions(
        *map_, brush_, anchor_, localIntent.positions, localIntent.context,
        localIntent.context.protectWalls, localIntent.context.protectMountains);
    if (localIntent.positions.empty()) {
      return;
    }
  }

  Domain::ChunkedMap scratchMap;
  for (const auto &pos : localIntent.positions) {
    if (const auto *existingTile = map_->getTile(pos)) {
      scratchMap.setTile(pos, existingTile->clone());
    }
  }

  tiles_.reserve(localIntent.positions.size());
  for (const auto &pos : localIntent.positions) {
    if (isCtrlErase) {
      PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                  pos.z - anchor_.z);
      if (auto *tempTile = scratchMap.getTile(pos)) {
        const auto *origTile = map_->getTile(pos);
        applyDirectUndrawOnTile(*brush_, *tempTile, localIntent.context);
        const auto *afterTile = scratchMap.getTile(pos);
        const bool mutated =
            !origTile || !afterTile || !origTile->hasSameState(afterTile);
        if (mutated) {
          previewTile.is_erase_preview = true;
          previewTile.replace_map_hooks = true;
          if (afterTile) {
            appendClassifiedTileItems(previewTile, *afterTile, origTile, true,
                                      true);
          } else if (origTile) {
            appendAllBeforeItemsAsRemoved(previewTile, *origTile);
            if (brush_->getType() == Brushes::BrushType::Carpet) {
              previewTile.use_closed_outer_silhouette = true;
            }
          }
        }
      }
      previewTile.zone_color = kCtrlEraseFootprintColor;
      previewTile.is_erase_footprint = true;
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
      continue;
    }

    if (localIntent.context.altReplace != nullptr &&
        localIntent.context.altReplace->active) {
      if (const auto *existing = scratchMap.getTile(pos)) {
        if (Brushes::Types::shouldSkipAltGroundPlacement(
                registry_, *existing, localIntent.context)) {
          continue;
        }
      } else if (!localIntent.context.altReplace->emptyOnly) {
        continue;
      }
    }

    if (!brush_->canDraw(scratchMap, pos)) {
      continue;
    }
    const bool existedBefore = (scratchMap.getTile(pos) != nullptr);
    auto *tempTile = scratchMap.getOrCreateTile(pos);
    if (!tempTile) {
      continue;
    }
    if (brush_->getType() == Brushes::BrushType::WallDecoration) {
      const auto *decoBrush =
          Brushes::asBrush<Brushes::WallDecorationBrush>(brush_);
      if (!decoBrush ||
          !decoBrush->applyToTile(*tempTile, localIntent.context)) {
        continue;
      }
    } else {
      applyDirectDrawOnTile(*brush_, *tempTile, localIntent.context);
    }

    const auto *afterTile = scratchMap.getTile(pos);
    if (!afterTile || (!existedBefore && afterTile->isEmpty())) {
      continue;
    }
    const bool isTableAltReplace =
        brush_->getType() == Brushes::BrushType::Table &&
        (localIntent.context.modifiers & Brushes::Modifiers::Alt) != 0u;
    if (isTableAltReplace) {
      if (const auto *origTile = map_->getTile(pos);
          origTile && origTile->hasSameState(afterTile)) {
        continue;
      }
    }

    PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                pos.z - anchor_.z);
    appendClassifiedTileItems(previewTile, *afterTile, map_->getTile(pos), true,
                              false);
    previewTile.replace_map_hooks = true;
    if (!previewTile.empty()) {
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
  }
}

void AutoborderBrushPreviewProvider::appendFallbackFootprintPreview(
    const std::vector<Domain::Position> &positions) const {
  if (!brush_ || !map_) {
    return;
  }

  const auto type = brush_->getType();
  if (type == Brushes::BrushType::OptionalBorder) {
    const auto *optBrush =
        Brushes::asBrush<Brushes::OptionalBorderBrush>(brush_);
    const bool forcePlace =
        (modifiers_ & ::MapEditor::Brushes::Modifiers::Alt) != 0u;
    tiles_.reserve(positions.size());
    for (const auto &pos : positions) {
      PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                  pos.z - anchor_.z);
      previewTile.zone_color = kOptionalBorderColor;
      previewTile.is_invalid =
          optBrush ? !optBrush->canDraw(*map_, pos, forcePlace)
                   : !brush_->canDraw(*map_, pos);
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
    return;
  }

  if (type != Brushes::BrushType::WallDecoration &&
      type != Brushes::BrushType::Ground && type != Brushes::BrushType::Wall &&
      type != Brushes::BrushType::Carpet && type != Brushes::BrushType::Table &&
      type != Brushes::BrushType::Border) {
    return;
  }

  const uint16_t fallbackId = brush_->getPreviewItemId();
  tiles_.reserve(positions.size());
  for (const auto &pos : positions) {
    PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                pos.z - anchor_.z);
    if (const auto *t = map_->getTile(pos)) {
      if (type == Brushes::BrushType::Ground) {
        if (t->getGround() && brush_->ownsItem(t->getGround())) {
          previewTile.addItem(t->getGround()->getServerId(),
                              t->getGround()->getCount());
        } else if (fallbackId != 0) {
          previewTile.addItem(fallbackId);
        }
      } else {
        for (const auto &item : t->getItems()) {
          if (item && brush_->ownsItem(item.get())) {
            previewTile.addItem(item->getServerId(), item->getCount());
          }
        }
        if (previewTile.empty() && fallbackId != 0) {
          previewTile.addItem(fallbackId);
        }
      }
    } else if (fallbackId != 0) {
      previewTile.addItem(fallbackId);
    }

    if (!previewTile.empty()) {
      if (type == Brushes::BrushType::Carpet) {
        previewTile.use_closed_outer_silhouette = true;
      }
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
  }
}

} // namespace MapEditor::Services::Preview
