#include "ZoneBrushPreviewProvider.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Zones/TileZoneStoreBase.h"
#include "Services/BrushSettingsService.h"

namespace MapEditor::Services::Preview {

namespace {
constexpr uint32_t kClearZoneColor = 0x80FF4444u;
} // namespace

ZoneBrushPreviewProvider::ZoneBrushPreviewProvider(
    uint32_t color, const BrushSettingsService *brushSettings,
    bool singleTileOnly, Core::TileIndicatorType indicator,
    const Brushes::IBrush *brush, const Domain::ChunkedMap *map)
    : color_(color), brushSettings_(brushSettings),
      singleTileOnly_(singleTileOnly), indicator_(indicator),
      brush_(brush), map_(map) {
  buildPreview();
}

uint32_t ZoneBrushPreviewProvider::resolveActiveColor() const {
  if (brush_ && brush_->getType() == Brushes::BrushType::Zone) {
    if (const auto *zoneBrush = Brushes::asBrush<Brushes::ZoneBrush>(brush_)) {
      const uint16_t zid = zoneBrush->getZoneId();
      if (zid == 0) {
        return kClearZoneColor;
      }
      const auto c = Domain::TileZoneStoreBase::colorForId(zid);
      return (0x80u << 24) | (static_cast<uint32_t>(c.r) << 16) |
             (static_cast<uint32_t>(c.g) << 8) | static_cast<uint32_t>(c.b);
    }
  }
  return color_;
}

bool ZoneBrushPreviewProvider::isActive() const {
  return resolveActiveColor() != 0 ||
         indicator_ != Core::TileIndicatorType::None;
}

Domain::Position ZoneBrushPreviewProvider::getAnchorPosition() const {
  return anchor_;
}

bool ZoneBrushPreviewProvider::checkSettingsChanged() const {
  if (resolveActiveColor() != cachedColor_) {
    return true;
  }
  if (brush_ && map_ && hasCursor_) {
    if (map_->getRevision() != cachedMapRevision_) {
      return true;
    }
    if (brush_->canDraw(*map_, anchor_) != cachedAnchorValid_) {
      return true;
    }
  }
  if (!customPositions_.empty() || singleTileOnly_) {
    return false;
  }
  if (!brushSettings_) {
    return false;
  }
  return brushSettings_->getRevision() != cachedSettingsRevision_;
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
  if (++contentRevision_ == 0u) {
    contentRevision_ = 1u;
  }

  const uint32_t activeColor = resolveActiveColor();
  cachedColor_ = activeColor;
  if (brushSettings_) {
    cachedSettingsRevision_ = brushSettings_->getRevision();
  }
  if (map_) {
    cachedMapRevision_ = map_->getRevision();
  }
  if (brush_ && map_ && hasCursor_) {
    cachedAnchorValid_ = brush_->canDraw(*map_, anchor_);
  }

  if (activeColor == 0 && indicator_ == Core::TileIndicatorType::None) {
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

  // Create a preview tile for each offset with zone color / indicator
  for (const auto &[dx, dy] : offsets) {
    PreviewTileData tile(dx, dy, 0);
    tile.zone_color = activeColor;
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
