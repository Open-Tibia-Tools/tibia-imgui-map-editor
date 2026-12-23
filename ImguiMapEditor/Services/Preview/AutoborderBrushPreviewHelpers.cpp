#include "AutoborderBrushPreviewProvider.h"

#include "Brushes/BrushDragShapes.h"
#include "Brushes/BrushFloorBelowOps.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/StructureBarrierFilter.h"
#include "Services/BrushSettingsService.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <random>
#include <set>
#include <vector>

namespace MapEditor::Services::Preview {

namespace {

constexpr uint32_t kDirectCtrlEraseColor = 0x55FF4444u;
constexpr uint32_t kFallbackOptionalColor = 0x80D7C45Au;

void appendTileItemsHelper(PreviewTileData &previewTile,
                           const Domain::Tile &tile) {
  if (const auto *ground = tile.getGround()) {
    previewTile.addItem(ground->getServerId(), ground->getCount());
  }
  for (const auto &item : tile.getItems()) {
    if (item) {
      previewTile.addItem(item->getServerId(), item->getCount());
    }
  }
}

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

} // namespace

void AutoborderBrushPreviewProvider::buildFloorBelowPreview(
    const std::vector<Domain::Position> &positions,
    const Autoborder::AutoborderExperimentalConfig *expCfg) const {
  if (!brush_ || !map_ || !brushSettings_ || anchor_.z >= Config::Map::MAX_FLOOR) return;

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
    const Domain::Position target{pos.x + ox, pos.y + oy, static_cast<int16_t>(pos.z + 1)};
    if (!inBounds(target)) continue;
    currentPositions.push_back(pos);
    belowSet.insert(target);
  }
  if (belowSet.empty()) return;
  const std::vector<Domain::Position> belowPositions(belowSet.begin(), belowSet.end());

  tiles_.reserve(currentPositions.size() + belowPositions.size());
  for (const auto &pos : currentPositions) {
    PreviewTileData punchTile(pos.x - anchor_.x, pos.y - anchor_.y, 0);
    punchTile.is_floor_below_punch = true;
    bounds_.expand(punchTile.relativePosition);
    tiles_.push_back(std::move(punchTile));
  }
  const auto *gb = dynamic_cast<const ::MapEditor::Brushes::GroundBrush *>(brush_);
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
  localCtx.brushSettings = const_cast<BrushSettingsService *>(brushSettings_);
  localCtx.brushRegistry = registry_;
  localCtx.clientData = clientData_;
  localCtx.experimentalConfig = expCfg ? &floorBelowExpCfg : nullptr;
  localCtx.activeStrokeBrush = brush_;
  localCtx.ownerBrushId =
      registry_ ? registry_->getBrushId(brush_) : ::MapEditor::Brushes::InvalidBrushId;
  std::mt19937 localRng(::MapEditor::Brushes::buildFloorBelowRngSeed(
      *brush_, localCtx, belowPositions, currentSeedValue()));
  localCtx.rng = &localRng;

  const bool autoBorder = brushSettings_->getAutoBorder();
  std::set<Domain::Position> belowTargets = belowSet;
  Domain::ChunkedMap scratchMap;
  if (autoBorder) {
    for (const auto &p : belowPositions) {
      for (int32_t dy = -1; dy <= 1; ++dy)
        for (int32_t dx = -1; dx <= 1; ++dx)
          if (const Domain::Position n{p.x + dx, p.y + dy, p.z}; inBounds(n)) belowTargets.insert(n);
    }
    for (const auto &p : belowTargets) cloneNeighborhood3x3(scratchMap, *map_, p);
  } else {
    for (const auto &p : belowPositions) cloneTileIfMissing(scratchMap, *map_, p);
  }

  for (const auto &bpos : belowPositions) {
    Domain::Tile *tile = scratchMap.getOrCreateTile(bpos);
    if (!tile) continue;
    if (autoBorder && registry_) {
      tile->removeItemsIf([this](const Domain::Item *item) {
        return item && registry_->isRegisteredBorderItem(static_cast<uint16_t>(item->getServerId()));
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
    if (!after) continue;
    const Domain::Tile *before = map_->getTile(p);
    if (!belowSet.contains(p) && before && before->hasSameState(after)) continue;
    PreviewTileData pt(p.x - anchor_.x, p.y - anchor_.y, static_cast<int16_t>(p.z - anchor_.z));
    appendTileItemsHelper(pt, *after);
    if (!pt.empty()) {
      bounds_.expand(pt.relativePosition);
      tiles_.push_back(std::move(pt));
    }
  }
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
       brush_->getType() == Brushes::BrushType::Carpet) &&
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
        const_cast<Brushes::IBrush *>(brush_)->undraw(scratchMap, tempTile,
                                                      localIntent.context);
        appendTileItemsHelper(previewTile, *tempTile);
        previewTile.replace_map_hooks = true;
      }
      previewTile.zone_color = kDirectCtrlEraseColor;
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
    auto *tempTile = scratchMap.getOrCreateTile(pos);
    if (!tempTile) {
      continue;
    }
    if (brush_->getType() == Brushes::BrushType::WallDecoration) {
      const auto *decoBrush =
          dynamic_cast<const Brushes::WallDecorationBrush *>(brush_);
      if (!decoBrush || !decoBrush->applyToTile(*tempTile, localIntent.context)) {
        continue;
      }
    } else {
      const_cast<Brushes::IBrush *>(brush_)->draw(scratchMap, tempTile,
                                                  localIntent.context);
    }

    PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                pos.z - anchor_.z);
    appendTileItemsHelper(previewTile, *tempTile);
    previewTile.replace_map_hooks = true;
    if (!previewTile.empty()) {
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
  }
}

void AutoborderBrushPreviewProvider::appendFallbackFootprintPreview(
    const std::vector<Domain::Position> &positions, bool isErase) const {
  if (!brush_ || !map_) {
    return;
  }

  const auto type = brush_->getType();
  if (type == Brushes::BrushType::OptionalBorder) {
    const auto *optBrush =
        dynamic_cast<const ::MapEditor::Brushes::OptionalBorderBrush *>(brush_);
    const bool forcePlace =
        (modifiers_ & ::MapEditor::Brushes::Modifiers::Alt) != 0u;
    tiles_.reserve(positions.size());
    for (const auto &pos : positions) {
      PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                  pos.z - anchor_.z);
      previewTile.zone_color =
          isErase ? kDirectCtrlEraseColor : kFallbackOptionalColor;
      if (!isErase) {
        previewTile.is_invalid =
            optBrush ? !optBrush->canDraw(*map_, pos, forcePlace)
                     : !brush_->canDraw(*map_, pos);
      }
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
    return;
  }

  if (isErase) {
    tiles_.reserve(positions.size());
    for (const auto &pos : positions) {
      PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                  pos.z - anchor_.z);
      previewTile.zone_color = kDirectCtrlEraseColor;
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
    return;
  }

  if (type != Brushes::BrushType::WallDecoration &&
      type != Brushes::BrushType::Ground && type != Brushes::BrushType::Wall &&
      type != Brushes::BrushType::Carpet && type != Brushes::BrushType::Table) {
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
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
  }
}

uint32_t AutoborderBrushPreviewProvider::hashExperimentalConfig(
    const Autoborder::AutoborderExperimentalConfig &cfg) noexcept {
  uint32_t h = Utils::kFnvOffsetBasis;
  auto mixBool = [&h](bool v) noexcept { Utils::mixSeed(h, v ? 1u : 0u); };
  auto mixFloat = [&h](float v) noexcept {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    Utils::mixSeed(h, bits);
  };
  Utils::mixSeed(h, static_cast<uint32_t>(cfg.z_order_mode));
  mixBool(cfg.enable_edge_feathering);
  mixFloat(cfg.edge_feathering_strength);
  Utils::mixSeed(h, static_cast<uint32_t>(cfg.edge_feathering_scale));
  mixBool(cfg.edge_feathering_auto_reroll);
  mixBool(cfg.enable_border_art);
  Utils::mixSeed(h, static_cast<uint32_t>(cfg.border_art_edge_style));
  Utils::mixSeed(h, static_cast<uint32_t>(cfg.border_art_stamp_pattern));
  mixBool(cfg.border_art_allow_ground_core);
  mixBool(cfg.border_art_auto_reroll);
  mixBool(cfg.border_art_no_stacked_diagonals);
  mixBool(cfg.border_art_invert_inner_outer);
  return h;
}

} // namespace MapEditor::Services::Preview
