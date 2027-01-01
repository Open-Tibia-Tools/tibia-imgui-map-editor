#include "AutoborderPreviewTileMaterializer.h"

#include "Brushes/BrushFloorBelowOps.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Core/BrushId.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "PreviewInternalHelpers.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Brushes/Core/IBrushSettings.h"
#include "Domain/IClientDataProvider.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <utility>

namespace MapEditor::Services::Preview {

namespace {

bool canDrawOptionalBorder(const ::MapEditor::Brushes::IBrush *brush,
                           const Domain::ChunkedMap &map,
                           const Domain::Position &pos, bool forcePlace) {
  if (const auto *optBrush = ::MapEditor::Brushes::asBrush<
          ::MapEditor::Brushes::OptionalBorderBrush>(brush)) {
    return optBrush->canDraw(map, pos, forcePlace);
  }
  return brush && brush->canDraw(map, pos);
}

void classifyGroundSlot(PreviewTileData &previewTile,
                        const Domain::Item *afterGround,
                        const Domain::Item *beforeGround,
                        PreviewItemRole changedRole,
                        PreviewItemRole unchangedRole) {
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
}

bool shouldUseCarpetClosedSilhouette(const PreviewTileData &previewTile,
                                     size_t startItemIdx) noexcept {
  if (!previewTile.removed_items.empty()) {
    return true;
  }
  for (size_t i = startItemIdx; i < previewTile.items.size(); ++i) {
    const auto role = previewTile.items[i].role;
    if (role == PreviewItemRole::Primary ||
        role == PreviewItemRole::AutoBorderDelta ||
        role == PreviewItemRole::Doomed) {
      return true;
    }
  }
  return false;
}

bool hasAnyPreviewDelta(std::span<const PreviewTileData> tiles) noexcept {
  for (const auto &pt : tiles) {
    if (!pt.removed_items.empty() || pt.is_invalid || pt.zone_color != 0u ||
        pt.is_erase_preview || pt.is_erase_footprint) {
      return true;
    }
    for (const auto &item : pt.items) {
      if (item.role == PreviewItemRole::Primary ||
          item.role == PreviewItemRole::AutoBorderDelta ||
          item.role == PreviewItemRole::Doomed) {
        return true;
      }
    }
  }
  return false;
}

} // namespace

AutoborderPreviewTileMaterializer::AutoborderPreviewTileMaterializer(
    const ::MapEditor::Brushes::IBrush *brush,
    const ::MapEditor::Brushes::IBrushSettings *brushSettings,
    const Domain::ChunkedMap *map,
    const ::MapEditor::Brushes::BrushRegistry *registry,
    const Domain::IClientDataProvider *clientData) noexcept
    : brush_(brush), brushSettings_(brushSettings), map_(map),
      registry_(registry), clientData_(clientData) {}

void AutoborderPreviewTileMaterializer::materializePlannedDiffs(
    const Autoborder::TileDiffList &diffs,
    const Autoborder::PlacementIntent &intent,
    std::span<const Domain::Position> sortedFootprint,
    const Domain::Position &anchor, uint32_t modifiers,
    const DiffEmitOptions &options, PreviewOutput out) {
  emittedMaskScratch_.assign(sortedFootprint.size(), 0u);
  out.tiles.reserve(diffs.size() + sortedFootprint.size());
  emitPlannedDiffs(diffs, intent, sortedFootprint, anchor, options, out);
  emitRemainingFootprint(sortedFootprint, intent, anchor, options, out);
  if (!options.isEraseMode && !options.isEraser) {
    applyNoOpFootprintFallbackIfUnchanged(out.tiles, anchor);
  }
  if (out.tiles.empty() && options.allowEmptyFallback) {
    appendFallbackFootprint(intent.positions, anchor, modifiers, out);
  }
}

void AutoborderPreviewTileMaterializer::materializeEraserFootprint(
    std::span<const Domain::Position> positions,
    const Domain::Position &anchor, uint32_t eraserTint,
    PreviewOutput out) const {
  out.tiles.reserve(positions.size());
  for (const auto &pos : positions) {
    PreviewTileData tile(pos.x - anchor.x, pos.y - anchor.y, pos.z - anchor.z);
    tile.zone_color = eraserTint;
    tile.is_erase_footprint = true;
    out.bounds.expand(tile.relativePosition);
    out.tiles.push_back(std::move(tile));
  }
}

void AutoborderPreviewTileMaterializer::emitPlannedDiffs(
    const Autoborder::TileDiffList &diffs,
    const Autoborder::PlacementIntent &intent,
    std::span<const Domain::Position> sortedFootprint,
    const Domain::Position &anchor, const DiffEmitOptions &options,
    PreviewOutput out) {
  auto markIfInFootprint = [&](const Domain::Position &pos) noexcept -> bool {
    if (sortedFootprint.empty()) {
      return false;
    }
    const auto it =
        std::lower_bound(sortedFootprint.begin(), sortedFootprint.end(), pos);
    if (it == sortedFootprint.end() || *it != pos) {
      return false;
    }
    emittedMaskScratch_[static_cast<size_t>(it - sortedFootprint.begin())] = 1u;
    return true;
  };

  for (const auto &diff : diffs) {
    const bool inFootprint = markIfInFootprint(diff.position);
    const bool isErase = options.isEraseMode || options.isEraser;
    const bool effectiveFootprint = inFootprint || options.isBorderArtDraw;
    const Domain::Tile *beforeTile =
        map_ ? map_->getTile(diff.position) : nullptr;
    if (!diff.after && !beforeTile && !inFootprint && !isErase &&
        !options.emitNullAfterReplacement) {
      continue;
    }

    PreviewTileData previewTile(diff.position.x - anchor.x,
                                diff.position.y - anchor.y,
                                diff.position.z - anchor.z);
    previewTile.is_primary_footprint = effectiveFootprint;
    if (inFootprint) {
      if (options.showFootprintOverlay) {
        previewTile.zone_color = options.footprintTint;
        previewTile.is_erase_footprint = true;
      } else if (options.isOptBorderDraw && map_ &&
                 !canDrawOptionalBorder(brush_, *map_, diff.position,
                                        intent.context.forcePlace)) {
        previewTile.zone_color = kOptionalBorderColor;
        previewTile.is_invalid = true;
      }
    }
    if (diff.after) {
      appendClassifiedTileItems(
          previewTile, *diff.after, beforeTile,
          {.inFootprint = effectiveFootprint, .isErase = isErase});
      previewTile.replace_map_hooks = true;
    } else {
      if (beforeTile) {
        appendAllBeforeItemsAsRemoved(previewTile, *beforeTile);
        if (!previewTile.removed_items.empty() && brush_ != nullptr &&
            brush_->getType() == ::MapEditor::Brushes::BrushType::Carpet) {
          previewTile.use_closed_outer_silhouette = true;
        }
        previewTile.replace_map_hooks = true;
      }
      if (options.emitNullAfterReplacement) {
        previewTile.is_erase_preview = true;
        previewTile.replace_map_hooks = true;
      }
    }
    if (isErase) {
      previewTile.is_erase_preview = true;
      previewTile.replace_map_hooks = true;
    }
    if (previewTile.empty()) {
      continue;
    }

    out.bounds.expand(previewTile.relativePosition);
    out.tiles.push_back(std::move(previewTile));
  }
}

void AutoborderPreviewTileMaterializer::emitRemainingFootprint(
    std::span<const Domain::Position> sortedFootprint,
    const Autoborder::PlacementIntent &intent, const Domain::Position &anchor,
    const DiffEmitOptions &options, PreviewOutput out) const {
  if (options.showFootprintOverlay) {
    for (size_t i = 0; i < sortedFootprint.size(); ++i) {
      if (emittedMaskScratch_[i] != 0u) {
        continue;
      }
      const auto &pos = sortedFootprint[i];
      PreviewTileData previewTile(pos.x - anchor.x, pos.y - anchor.y,
                                  pos.z - anchor.z);
      previewTile.zone_color = options.footprintTint;
      previewTile.is_erase_footprint = true;
      out.bounds.expand(previewTile.relativePosition);
      out.tiles.push_back(std::move(previewTile));
    }
    return;
  }

  if (!options.isOptBorderDraw || !map_) {
    return;
  }
  for (size_t i = 0; i < sortedFootprint.size(); ++i) {
    if (emittedMaskScratch_[i] != 0u) {
      continue;
    }
    const auto &pos = sortedFootprint[i];
    if (!canDrawOptionalBorder(brush_, *map_, pos, intent.context.forcePlace)) {
      PreviewTileData previewTile(pos.x - anchor.x, pos.y - anchor.y,
                                  pos.z - anchor.z);
      previewTile.zone_color = kOptionalBorderColor;
      previewTile.is_invalid = true;
      out.bounds.expand(previewTile.relativePosition);
      out.tiles.push_back(std::move(previewTile));
    }
  }
}

void AutoborderPreviewTileMaterializer::appendClassifiedTileItems(
    PreviewTileData &previewTile, const Domain::Tile &afterTile,
    const Domain::Tile *beforeTile, TileClassifyMode mode) const {
  previewTile.is_primary_footprint = mode.inFootprint;

  const PreviewItemRole unchangedRole =
      mode.isErase ? PreviewItemRole::Surviving
                   : PreviewItemRole::ContextExisting;
  const PreviewItemRole changedRole =
      mode.isErase ? PreviewItemRole::AutoBorderDelta
                   : (mode.inFootprint ? PreviewItemRole::Primary
                                       : PreviewItemRole::AutoBorderDelta);
  const size_t startItemIdx = previewTile.items.size();
  const bool isValidGroundFootprint =
      !mode.isErase && mode.inFootprint && !previewTile.is_invalid &&
      brush_ != nullptr &&
      brush_->getType() == ::MapEditor::Brushes::BrushType::Ground;
  classifyGroundSlot(previewTile, afterTile.getGround(),
                     beforeTile ? beforeTile->getGround() : nullptr,
                     changedRole, unchangedRole);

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
            bi.get(), bi->getServerId(),
            static_cast<uint16_t>(bi->getSubtype()), false};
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
    if (!item) {
      continue;
    }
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
    if (!matchedBefore) {
      hasAddedDelta = true;
    }
  }

  if (beforeTile != nullptr) {
    const bool isAlignedMorph =
        hasAddedDelta && brush_ != nullptr &&
        (brush_->getType() == ::MapEditor::Brushes::BrushType::Wall ||
         brush_->getType() == ::MapEditor::Brushes::BrushType::Table ||
         brush_->getType() == ::MapEditor::Brushes::BrushType::Carpet);
    for (size_t i = 0; i < beforeCount; ++i) {
      if (beforeKeys[i].matched || !beforeKeys[i].item) {
        continue;
      }
      if (isAlignedMorph && brush_->ownsItem(beforeKeys[i].item)) {
        continue;
      }
      const uint16_t bsub =
          static_cast<uint16_t>(beforeKeys[i].item->getSubtype());
      previewTile.addRemovedItem(beforeKeys[i].serverId, bsub, bsub);
    }
  }

  for (size_t idx = 0; idx < afterItems.size(); ++idx) {
    const auto &item = afterItems[idx];
    if (!item) {
      continue;
    }
    PreviewItemRole itemRole = unchangedRole;
    if (afterMatched[idx] == 0u) {
      itemRole = (isValidGroundFootprint && !brush_->ownsItem(item.get()))
                     ? PreviewItemRole::AutoBorderDelta
                     : changedRole;
    }
    previewTile.addItem(item->getServerId(), item->getCount(), 0.0f,
                        std::nullopt, itemRole);
  }

  if (brush_ != nullptr &&
      brush_->getType() == ::MapEditor::Brushes::BrushType::Carpet &&
      shouldUseCarpetClosedSilhouette(previewTile, startItemIdx)) {
    previewTile.use_closed_outer_silhouette = true;
  }
}

void AutoborderPreviewTileMaterializer::applyNoOpFootprintFallbackIfUnchanged(
    std::vector<PreviewTileData> &tiles, const Domain::Position &anchor) const {
  if (!brush_ || !map_ || tiles.empty() || hasAnyPreviewDelta(tiles)) {
    return;
  }

  for (auto &pt : tiles) {
    if (!pt.is_primary_footprint || pt.is_invalid || pt.items.empty()) {
      continue;
    }
    const Domain::Position worldPos{
        anchor.x + pt.relativePosition.x, anchor.y + pt.relativePosition.y,
        static_cast<int16_t>(anchor.z + pt.relativePosition.z)};
    if (const Domain::Tile *beforeTile = map_->getTile(worldPos)) {
      promoteNoOpFootprintTile(pt, *beforeTile);
    }
  }
}

void AutoborderPreviewTileMaterializer::promoteNoOpFootprintTile(
    PreviewTileData &pt, const Domain::Tile &beforeTile) const {
  const auto brushType = brush_->getType();
  const bool isOptBorder =
      (brushType == ::MapEditor::Brushes::BrushType::OptionalBorder);
  const bool isGround = (brushType == ::MapEditor::Brushes::BrushType::Ground);
  const bool isCarpet = (brushType == ::MapEditor::Brushes::BrushType::Carpet);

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
  const Domain::Item *beforeGround = beforeTile.getGround();
  if (beforeGround && pt.items[0].itemId == beforeGround->getServerId() &&
      pt.items[0].subtype == beforeGround->getCount() &&
      isGroundSlot(pt.items[0].itemId, beforeGround)) {
    if (isOwnedTarget(beforeGround)) {
      pt.items[0].role = PreviewItemRole::Primary;
      promotedAny = true;
    }
    itemStart = 1;
  }

  const auto &beforeItems = beforeTile.getItems();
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

void AutoborderPreviewTileMaterializer::materializeFloorBelow(
    const FloorBelowRequest &request, PreviewOutput out) const {
  if (!brush_ || !map_ || !brushSettings_ ||
      request.anchor.z >= Config::Map::MAX_FLOOR) {
    return;
  }
  const auto *gb =
      ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::GroundBrush>(brush_);
  if (!gb) {
    return;
  }

  ::MapEditor::Brushes::DrawContext localCtx;
  localCtx.modifiers = request.modifiers;
  localCtx.forcePlace =
      ::MapEditor::Brushes::Modifiers::isForcePlace(request.modifiers);
  localCtx.brushSettings = brushSettings_;
  localCtx.brushRegistry = registry_;
  localCtx.clientData = clientData_;
  localCtx.experimentalConfig = request.expCfg;
  localCtx.activeStrokeBrush = brush_;
  localCtx.ownerBrushId =
      registry_ ? registry_->getBrushId(brush_) : Core::InvalidBrushId;

  const auto plan = ::MapEditor::Brushes::planGroundFloorBelow(
      *map_, registry_, *gb, request.positions, localCtx,
      ::MapEditor::Brushes::FloorBelowPlanOptions{
          .offsetX = brushSettings_->getFloorBelowOffsetX(),
          .offsetY = brushSettings_->getFloorBelowOffsetY(),
          .autoBorder = brushSettings_->getAutoBorder() &&
                        brushSettings_->getPreviewBorder(),
          .seedNonce = request.seed,
      });
  if (!plan.has_value()) {
    return;
  }

  out.tiles.reserve(plan->currentPositions.size() + plan->belowDiffs.size());
  for (const auto &pos : plan->currentPositions) {
    PreviewTileData punchTile(pos.x - request.anchor.x,
                              pos.y - request.anchor.y, 0);
    punchTile.is_floor_below_punch = true;
    out.bounds.expand(punchTile.relativePosition);
    out.tiles.push_back(std::move(punchTile));
  }

  for (const auto &diff : plan->belowDiffs) {
    const auto &p = diff.position;
    const Domain::Tile *before = map_->getTile(p);
    if (!diff.after) {
      if (diff.inFootprint || !before) {
        continue;
      }
      PreviewTileData pt(p.x - request.anchor.x, p.y - request.anchor.y,
                         static_cast<int16_t>(p.z - request.anchor.z));
      pt.is_primary_footprint = false;
      pt.replace_map_hooks = true;
      appendAllBeforeItemsAsRemoved(pt, *before);
      if (!pt.empty()) {
        out.bounds.expand(pt.relativePosition);
        out.tiles.push_back(std::move(pt));
      }
      continue;
    }

    PreviewTileData pt(p.x - request.anchor.x, p.y - request.anchor.y,
                       static_cast<int16_t>(p.z - request.anchor.z));
    pt.is_primary_footprint = diff.inFootprint;
    appendClassifiedTileItems(
        pt, *diff.after, before,
        {.inFootprint = diff.inFootprint, .isErase = false});
    pt.replace_map_hooks = true;
    if (!pt.empty()) {
      out.bounds.expand(pt.relativePosition);
      out.tiles.push_back(std::move(pt));
    }
  }
  applyNoOpFootprintFallbackIfUnchanged(out.tiles, request.anchor);
}

void AutoborderPreviewTileMaterializer::appendFallbackFootprint(
    std::span<const Domain::Position> positions,
    const Domain::Position &anchor, uint32_t modifiers,
    PreviewOutput out) const {
  if (!brush_ || !map_) {
    return;
  }

  const auto type = brush_->getType();
  if (type == ::MapEditor::Brushes::BrushType::OptionalBorder) {
    const auto *optBrush =
        ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::OptionalBorderBrush>(
            brush_);
    const bool forcePlace =
        (modifiers & ::MapEditor::Brushes::Modifiers::Alt) != 0u;
    out.tiles.reserve(positions.size());
    for (const auto &pos : positions) {
      PreviewTileData previewTile(pos.x - anchor.x, pos.y - anchor.y,
                                  pos.z - anchor.z);
      previewTile.zone_color = kOptionalBorderColor;
      previewTile.is_invalid =
          optBrush ? !optBrush->canDraw(*map_, pos, forcePlace)
                   : !brush_->canDraw(*map_, pos);
      out.bounds.expand(previewTile.relativePosition);
      out.tiles.push_back(std::move(previewTile));
    }
    return;
  }

  if (type != ::MapEditor::Brushes::BrushType::WallDecoration &&
      type != ::MapEditor::Brushes::BrushType::Ground &&
      type != ::MapEditor::Brushes::BrushType::Wall &&
      type != ::MapEditor::Brushes::BrushType::Carpet &&
      type != ::MapEditor::Brushes::BrushType::Table &&
      type != ::MapEditor::Brushes::BrushType::Border) {
    return;
  }

  const uint16_t fallbackId = brush_->getPreviewItemId();
  out.tiles.reserve(positions.size());
  for (const auto &pos : positions) {
    PreviewTileData previewTile(pos.x - anchor.x, pos.y - anchor.y,
                                pos.z - anchor.z);
    if (const auto *t = map_->getTile(pos)) {
      if (type == ::MapEditor::Brushes::BrushType::Ground) {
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
      if (type == ::MapEditor::Brushes::BrushType::Carpet) {
        previewTile.use_closed_outer_silhouette = true;
      }
      out.bounds.expand(previewTile.relativePosition);
      out.tiles.push_back(std::move(previewTile));
    }
  }
}

} // namespace MapEditor::Services::Preview
