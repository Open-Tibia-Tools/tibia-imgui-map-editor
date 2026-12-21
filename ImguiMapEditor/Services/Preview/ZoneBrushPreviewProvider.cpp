#include "ZoneBrushPreviewProvider.h"
#include "Brushes/Core/IBrush.h"
#include "Services/BrushSettingsService.h"

namespace MapEditor::Services::Preview {

ZoneBrushPreviewProvider::ZoneBrushPreviewProvider(
    uint32_t color, const BrushSettingsService *brushSettings,
    bool singleTileOnly, Core::TileIndicatorType indicator,
    const Brushes::IBrush *brush, const Domain::ChunkedMap *map)
    : color_(color), brushSettings_(brushSettings),
      singleTileOnly_(singleTileOnly), indicator_(indicator),
      brush_(brush), map_(map) {
  buildPreview();
}

bool ZoneBrushPreviewProvider::isActive() const {
  return color_ != 0 || indicator_ != Core::TileIndicatorType::None;
}

Domain::Position ZoneBrushPreviewProvider::getAnchorPosition() const {
  return anchor_;
}

bool ZoneBrushPreviewProvider::checkSettingsChanged() const {
  if (!customPositions_.empty() || singleTileOnly_) {
    return false;
  }
  if (!brushSettings_) {
    return false;
  }
  auto offsets = brushSettings_->getBrushOffsets();
  return offsets != cachedOffsets_;
}

const std::vector<PreviewTileData> &ZoneBrushPreviewProvider::getTiles() const {
  if (checkSettingsChanged()) {
    needsRegen_ = true;
  }

  if (needsRegen_) {
    buildPreview();
  }
  return tiles_;
}

PreviewBounds ZoneBrushPreviewProvider::getBounds() const { return bounds_; }

void ZoneBrushPreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  if (((brush_ && map_) || !customPositions_.empty()) &&
      (!hasCursor_ || cursor != anchor_)) {
    hasCursor_ = true;
    needsRegen_ = true;
  }
  anchor_ = cursor;
}

void ZoneBrushPreviewProvider::regenerate() { buildPreview(); }

void ZoneBrushPreviewProvider::buildPreview() const {
  tiles_.clear();
  bounds_ = PreviewBounds();
  needsRegen_ = false;

  if (color_ == 0 && indicator_ == Core::TileIndicatorType::None) {
    cachedOffsets_.clear();
    return;
  }

  // Get brush offsets from settings service, or use single tile
  std::vector<std::pair<int, int>> offsets;

  if (!customPositions_.empty()) {
    offsets.reserve(customPositions_.size());
    for (const auto &p : customPositions_) {
      offsets.emplace_back(p.x - anchor_.x, p.y - anchor_.y);
    }
  } else if (singleTileOnly_) {
    offsets.emplace_back(0, 0);
  } else if (brushSettings_) {
    offsets = brushSettings_->getBrushOffsets();
  } else {
    offsets.emplace_back(0, 0);
  }

  cachedOffsets_ = offsets;

  // Create a preview tile for each offset with zone color / indicator
  for (const auto &[dx, dy] : offsets) {
    PreviewTileData tile(dx, dy, 0);
    tile.zone_color = color_;
    tile.indicator_type = indicator_;
    if (brush_ && map_ && hasCursor_) {
      tile.is_invalid = !brush_->canDraw(
          *map_, Domain::Position{anchor_.x + dx, anchor_.y + dy, anchor_.z});
    }
    tiles_.push_back(std::move(tile));

    bounds_.expand(dx, dy, 0);
  }
}

} // namespace MapEditor::Services::Preview
