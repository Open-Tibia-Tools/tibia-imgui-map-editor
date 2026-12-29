#include "AutoborderBrushPreviewProvider.h"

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
#include "Domain/Tile.h"
#include "PreviewInternalHelpers.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include <array>
#include <cstdint>
#include <vector>

namespace MapEditor::Services::Preview {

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

void AutoborderBrushPreviewProvider::applyNoOpFootprintFallbackIfUnchanged() {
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
    const Autoborder::AutoborderExperimentalConfig *expCfg) {
  if (!brush_ || !map_ || !brushSettings_ ||
      anchor_.z >= Config::Map::MAX_FLOOR) {
    return;
  }
  const auto *gb = Brushes::asBrush<Brushes::GroundBrush>(brush_);
  if (!gb) {
    return;
  }

  ::MapEditor::Brushes::DrawContext localCtx;
  localCtx.modifiers = modifiers_;
  localCtx.forcePlace = ::MapEditor::Brushes::Modifiers::isForcePlace(modifiers_);
  localCtx.brushSettings = brushSettings_;
  localCtx.brushRegistry = registry_;
  localCtx.clientData = clientData_;
  localCtx.experimentalConfig = expCfg;
  localCtx.activeStrokeBrush = brush_;
  localCtx.ownerBrushId =
      registry_ ? registry_->getBrushId(brush_) : Core::InvalidBrushId;

  const auto plan = Brushes::planGroundFloorBelow(
      *map_, registry_, *gb, positions, localCtx,
      Brushes::FloorBelowPlanOptions{
          .offsetX = brushSettings_->getFloorBelowOffsetX(),
          .offsetY = brushSettings_->getFloorBelowOffsetY(),
          .autoBorder = brushSettings_->getAutoBorder() &&
                        brushSettings_->getPreviewBorder(),
          .seedNonce = currentSeedValue(),
      });
  if (!plan.has_value()) {
    return;
  }

  tiles_.reserve(plan->currentPositions.size() + plan->belowDiffs.size());
  for (const auto &pos : plan->currentPositions) {
    PreviewTileData punchTile(pos.x - anchor_.x, pos.y - anchor_.y, 0);
    punchTile.is_floor_below_punch = true;
    bounds_.expand(punchTile.relativePosition);
    tiles_.push_back(std::move(punchTile));
  }

  for (const auto &diff : plan->belowDiffs) {
    const auto &p = diff.position;
    const Domain::Tile *before = map_->getTile(p);
    if (!diff.after) {
      if (diff.inFootprint || !before) {
        continue;
      }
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

    PreviewTileData pt(p.x - anchor_.x, p.y - anchor_.y,
                       static_cast<int16_t>(p.z - anchor_.z));
    pt.is_primary_footprint = diff.inFootprint;
    appendClassifiedTileItems(pt, *diff.after, before, diff.inFootprint, false);
    pt.replace_map_hooks = true;
    if (!pt.empty()) {
      bounds_.expand(pt.relativePosition);
      tiles_.push_back(std::move(pt));
    }
  }
  applyNoOpFootprintFallbackIfUnchanged();
}

void AutoborderBrushPreviewProvider::appendFallbackFootprintPreview(
    const std::vector<Domain::Position> &positions) {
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
