#include "WallSwapPreviewProvider.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include <algorithm>

namespace MapEditor::Services::Preview {

namespace {
constexpr uint32_t kWallSwapTintArgb = 0x3550C8FFu;
} // namespace

WallSwapPreviewProvider::WallSwapPreviewProvider(
    const Brushes::WallBrush *targetBrush, Brushes::BrushRegistry *registry,
    const Domain::ChunkedMap *map, const BrushSettingsService *settings,
    uint32_t initialSeed)
    : targetBrush_(targetBrush), registry_(registry), map_(map),
      settings_(settings), seed_(initialSeed != 0u ? initialSeed : 1u) {}

bool WallSwapPreviewProvider::isActive() const {
  return targetBrush_ != nullptr && registry_ != nullptr && map_ != nullptr;
}

void WallSwapPreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  if (!hasBuiltOnce_ || cursor != anchor_) {
    anchor_ = cursor;
    needsRegen_ = true;
  }
}

const std::vector<PreviewTileData> &WallSwapPreviewProvider::getTiles() const {
  ensureBuilt();
  return tiles_;
}

const Map::WallSwapPlan &WallSwapPreviewProvider::getCachedPlan() const {
  ensureBuilt();
  return cachedPlan_;
}

void WallSwapPreviewProvider::ensureBuilt() const {
  if (!isActive()) {
    tiles_.clear();
    bounds_ = PreviewBounds::fromSingle();
    cachedPlan_ = {};
    componentLookup_.clear();
    return;
  }

  const uint32_t mapRev = map_->getRevision();
  const bool autoBorder = !settings_ || settings_->getAutoBorder();
  const bool mapOrSettingChanged =
      !hasBuiltOnce_ || mapRev != cachedMapRevision_ ||
      autoBorder != cachedAutoBorder_ || forceRebuild_;

  if (!needsRegen_ && !mapOrSettingChanged) {
    return;
  }

  // Smart cache: hovering another tile inside the same connected wall component
  // keeps the exact swap preview without re-running BFS or rebuilding tiles.
  if (!mapOrSettingChanged && cachedPlan_.valid &&
      std::binary_search(componentLookup_.begin(), componentLookup_.end(),
                         anchor_)) {
    // Re-anchor relative tile positions to the new cursor tile.
    tiles_.clear();
    tiles_.reserve(cachedPlan_.diffs.size());
    bounds_ = PreviewBounds{};
    for (const auto &diff : cachedPlan_.diffs) {
      PreviewTileData pt(diff.position.x - anchor_.x,
                         diff.position.y - anchor_.y,
                         diff.position.z - anchor_.z);
      if (diff.after) {
        if (const auto *g = diff.after->getGround()) {
          pt.addItem(g->getServerId(), g->getCount());
        }
        for (const auto &item : diff.after->getItems()) {
          if (item) {
            pt.addItem(item->getServerId(), item->getCount());
          }
        }
      }
      pt.replace_map_hooks = true;
      if (std::binary_search(componentLookup_.begin(), componentLookup_.end(),
                             diff.position)) {
        pt.zone_color = kWallSwapTintArgb;
      }
      bounds_.expand(pt.relativePosition);
      tiles_.push_back(std::move(pt));
    }
    needsRegen_ = false;
    if (++contentRevision_ == 0u) {
      contentRevision_ = 1u;
    }
    return;
  }

  cachedPlan_ = Map::planWallMaterialSwap(*map_, *registry_, anchor_,
                                          *targetBrush_, seed_, autoBorder);
  componentLookup_ = cachedPlan_.componentPositions;
  std::sort(componentLookup_.begin(), componentLookup_.end());

  tiles_.clear();
  bounds_ = PreviewBounds{};
  tiles_.reserve(cachedPlan_.diffs.size());
  for (const auto &diff : cachedPlan_.diffs) {
    PreviewTileData pt(diff.position.x - anchor_.x,
                       diff.position.y - anchor_.y,
                       diff.position.z - anchor_.z);
    if (diff.after) {
      if (const auto *g = diff.after->getGround()) {
        pt.addItem(g->getServerId(), g->getCount());
      }
      for (const auto &item : diff.after->getItems()) {
        if (item) {
          pt.addItem(item->getServerId(), item->getCount());
        }
      }
    }
    pt.replace_map_hooks = true;
    if (std::binary_search(componentLookup_.begin(), componentLookup_.end(),
                           diff.position)) {
      pt.zone_color = kWallSwapTintArgb;
    }
    bounds_.expand(pt.relativePosition);
    tiles_.push_back(std::move(pt));
  }

  cachedMapRevision_ = mapRev;
  cachedAutoBorder_ = autoBorder;
  hasBuiltOnce_ = true;
  needsRegen_ = false;
  forceRebuild_ = false;
  if (++contentRevision_ == 0u) {
    contentRevision_ = 1u;
  }
}

} // namespace MapEditor::Services::Preview
