#include "BrushDragShapes.h"

#include "BrushController.h"
#include "Core/Config.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Preview/SpawnPreviewProvider.h"
#include "Types/BrushUtils.h"
#include "Types/RawBrush.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace MapEditor::Brushes {

namespace {
constexpr int32_t kMaxGeometricDragSpan = 256;

Domain::Position clampDragEnd(const Domain::Position &start,
                              const Domain::Position &end) {
  return {
      std::clamp(end.x, start.x - kMaxGeometricDragSpan,
                 start.x + kMaxGeometricDragSpan),
      std::clamp(end.y, start.y - kMaxGeometricDragSpan,
                 start.y + kMaxGeometricDragSpan),
      start.z,
  };
}
} // namespace

bool supportsGeometricDrag(const IBrush *brush) noexcept {
  if (!brush) {
    return false;
  }
  switch (brush->getType()) {
  case BrushType::Ground:
  case BrushType::Wall:
  case BrushType::Table:
  case BrushType::Carpet:
  case BrushType::Border:
  case BrushType::House:
  case BrushType::Flag:
  case BrushType::Zone:
  case BrushType::Raw:
  case BrushType::OptionalBorder:
  case BrushType::Eraser:
    return true;
  case BrushType::Doodad:
  case BrushType::Spawn:
  case BrushType::Door:
  case BrushType::WallDecoration:
  case BrushType::Creature:
  case BrushType::HouseExit:
  case BrushType::Waypoint:
  case BrushType::TownTemple:
  case BrushType::Placeholder:
    return false;
  }
  return false;
}

DragShapeTiles computeGeometricDragTiles(const IBrush &brush,
                                         Services::BrushShape shape,
                                         Domain::Position start,
                                         Domain::Position end) {
  DragShapeTiles result;
  end = clampDragEnd(start, end);
  const int16_t z = start.z;

  if (brush.getType() == BrushType::Wall) {
    const int32_t minX = std::min(start.x, end.x);
    const int32_t maxX = std::max(start.x, end.x);
    const int32_t minY = std::min(start.y, end.y);
    const int32_t maxY = std::max(start.y, end.y);
    for (int32_t y = minY - 1; y <= maxY + 1; ++y) {
      for (int32_t x = minX - 1; x <= maxX + 1; ++x) {
        if (((x == minX || x == maxX) || (y == minY || y == maxY)) &&
            (x >= minX && x <= maxX) && (y >= minY && y <= maxY)) {
          result.drawTiles.emplace_back(x, y, z);
        }
      }
    }
    return result;
  }

  if (shape == Services::BrushShape::Square) {
    const int32_t minX = std::min(start.x, end.x);
    const int32_t maxX = std::max(start.x, end.x);
    const int32_t minY = std::min(start.y, end.y);
    const int32_t maxY = std::max(start.y, end.y);
    for (int32_t x = minX; x <= maxX; ++x) {
      for (int32_t y = minY; y <= maxY; ++y) {
        result.drawTiles.emplace_back(x, y, z);
      }
    }
    return result;
  }

  // Exact Redux square-anchored filled circle formula (drawing_controller.cpp:351-393).
  const int32_t width =
      std::max(std::abs(end.y - start.y), std::abs(end.x - start.x));
  const int32_t startX = (end.x < start.x) ? (start.x - width) : start.x;
  const int32_t endX = startX + width;
  const int32_t startY = (end.y < start.y) ? (start.y - width) : start.y;
  const int32_t endY = startY + width;
  const int32_t centerX = startX + (endX - startX) / 2;
  const int32_t centerY = startY + (endY - startY) / 2;
  const float radii = static_cast<float>(width) / 2.0f + 0.005f;

  for (int32_t y = startY; y <= endY; ++y) {
    const float dy = static_cast<float>(centerY - y);
    for (int32_t x = startX; x <= endX; ++x) {
      const float dx = static_cast<float>(centerX - x);
      if (std::hypot(dx, dy) < radii) {
        result.drawTiles.emplace_back(x, y, z);
      }
    }
  }
  return result;
}

GeometricDragMetrics
computeGeometricDragMetrics(const IBrush &brush, Services::BrushShape shape,
                            Domain::Position start, Domain::Position end) {
  const Domain::Position clampedEnd = clampDragEnd(start, end);
  GeometricDragMetrics metrics;
  metrics.start = start;
  metrics.end = clampedEnd;
  metrics.width = std::abs(clampedEnd.x - start.x) + 1;
  metrics.height = std::abs(clampedEnd.y - start.y) + 1;
  metrics.tileCount =
      computeGeometricDragTiles(brush, shape, start, clampedEnd).drawTiles.size();
  return metrics;
}

std::pair<Domain::Position, int>
computeSpawnDragRect(const Domain::Position &start,
                     const Domain::Position &current,
                     const Services::BrushSettingsService *settings) {
  if (current.x == start.x && current.y == start.y) {
    const int defRadius = settings ? settings->getDefaultSpawnRadius()
                                   : Config::Spawn::DEFAULT_RADIUS;
    return {start, std::clamp(defRadius, Config::Spawn::MIN_RADIUS,
                              Config::Spawn::MAX_RADIUS)};
  }
  const int32_t minX = std::min(start.x, current.x);
  const int32_t maxX = std::max(start.x, current.x);
  const int32_t minY = std::min(start.y, current.y);
  const int32_t maxY = std::max(start.y, current.y);
  const Domain::Position center{(minX + maxX) / 2, (minY + maxY) / 2, start.z};
  const int32_t halfExtent = ((maxX - minX) / 2 + (maxY - minY) / 2) / 2;
  const int radius = std::clamp(static_cast<int>(halfExtent),
                                Config::Spawn::MIN_RADIUS,
                                Config::Spawn::MAX_RADIUS);
  return {center, radius};
}

void BrushController::continueSpawnRectStroke(const Domain::Position &pos) {
  if (strokeEraseMode_) {
    if (lastStrokePos_.has_value() && lastStrokePos_->z == pos.z) {
      for (const auto &p : getLinePositions(*lastStrokePos_, pos)) {
        eraseRecordedPosition(p);
      }
    } else {
      eraseRecordedPosition(pos);
    }
    lastStrokePos_ = pos;
    return;
  }

  // Redux parity (drawing_controller.cpp:59-66, 117-146):
  // Only Shift+Drag enters SpawnRect drag sizing. Plain click/drag places a
  // single default-radius spawn at start and does not smear or resize.
  if ((strokeModifiers_ & Modifiers::Shift) == 0) {
    if (!spawnDragStart_.has_value()) {
      spawnDragStart_ = pos;
      spawnDragCurrent_ = pos;
      paintRecordedPosition(pos, strokeModifiers_, false);
    }
    lastStrokePos_ = pos;
    return;
  }

  if (!spawnDragStart_.has_value()) {
    spawnDragStart_ = pos;
  }
  spawnDragCurrent_ = pos;
  const auto [center, radius] = computeSpawnDragRect(
      *spawnDragStart_, *spawnDragCurrent_, brushSettingsService_);
  if (previewService_) {
    if (auto *spawnPreview =
            dynamic_cast<Services::Preview::SpawnPreviewProvider *>(
                previewService_->getProvider())) {
      spawnPreview->setDragOverride(center, radius);
    }
  }
  lastStrokePos_ = pos;
}

bool BrushController::finishSpawnRectStroke() {
  if (previewService_) {
    if (auto *spawnPreview =
            dynamic_cast<Services::Preview::SpawnPreviewProvider *>(
                previewService_->getProvider())) {
      spawnPreview->clearDragOverride();
    }
  }
  if ((strokeModifiers_ & Modifiers::Shift) == 0) {
    return !paintedPositions_.empty();
  }
  if (!spawnDragStart_.has_value() || !map_ || !historyManager_) {
    return false;
  }
  const Domain::Position endPos =
      spawnDragCurrent_.has_value() ? *spawnDragCurrent_ : *spawnDragStart_;
  const auto [center, radius] =
      computeSpawnDragRect(*spawnDragStart_, endPos, brushSettingsService_);
  if (!spawnBrush_.canDraw(*map_, center)) {
    return false;
  }
  historyManager_->recordTileBefore(center, map_->getTile(center));
  Domain::Tile *tile = map_->getOrCreateTile(center);
  if (!tile) {
    return false;
  }
  const auto ctx = createDrawContext(strokeModifiers_, false);
  spawnBrush_.drawWithRadius(*map_, tile, ctx, radius);
  paintedPositions_.insert(std::make_tuple(center.x, center.y, center.z));
  notifyTilesMutated({center});
  return true;
}

void BrushController::continueGeometricDragStroke(const Domain::Position &pos) {
  if (!currentBrush_) {
    return;
  }
  if (!geometricDragStart_.has_value()) {
    geometricDragStart_ = pos;
    if (!strokeEraseMode_ && (strokeModifiers_ & Modifiers::Alt) != 0 &&
        !altReplaceState_.active && map_) {
      bool isGroundReplace = (currentBrush_->getType() == BrushType::Ground);
      if (!isGroundReplace && currentBrush_->getType() == BrushType::Raw) {
        if (const auto *raw = dynamic_cast<const RawBrush *>(currentBrush_)) {
          const Domain::ItemType *type = raw->getCachedType();
          if (!type && clientData_) {
            type = clientData_->getItemTypeByServerId(raw->getItemId());
          }
          isGroundReplace = type && type->isGround();
        }
      }
      if (isGroundReplace) {
        altReplaceState_ = Types::captureAltGroundReplaceState(
            registry_, map_->getTile(*geometricDragStart_));
        if (previewService_) {
          previewService_->setLatchedAltReplace(altReplaceState_);
        }
      }
    }
  }
  geometricDragCurrent_ = pos;
  const auto shape = brushSettingsService_
                         ? brushSettingsService_->getBrushShape()
                         : Services::BrushShape::Square;
  const auto tiles = computeGeometricDragTiles(
      *currentBrush_, shape, *geometricDragStart_, *geometricDragCurrent_);
  if (previewService_) {
    previewService_->setCustomFootprintOverride(tiles.drawTiles);
  }
  lastStrokePos_ = pos;
}

bool BrushController::finishGeometricDragStroke() {
  if (previewService_) {
    previewService_->clearCustomFootprintOverride();
  }
  if (!currentBrush_ || !geometricDragStart_.has_value() || !map_ ||
      !historyManager_) {
    return false;
  }
  const Domain::Position endPos = geometricDragCurrent_.has_value()
                                      ? *geometricDragCurrent_
                                      : *geometricDragStart_;
  const auto shape = brushSettingsService_
                         ? brushSettingsService_->getBrushShape()
                         : Services::BrushShape::Square;
  const auto tiles =
      computeGeometricDragTiles(*currentBrush_, shape, *geometricDragStart_, endPos);
  if (tiles.drawTiles.empty()) {
    return false;
  }
  // Latch Ctrl/Alt modifiers captured at stroke start so releasing a modifier
  // key slightly before LMB never flips Erase->Draw or Alt-Replace->Overwrite.
  const bool latchedEraseMode = strokeEraseMode_;
  const uint32_t latchedModifiers = strokeModifiers_;
  if (latchedEraseMode) {
    return eraseRecordedPositions(tiles.drawTiles);
  }
  if ((latchedModifiers & Modifiers::Alt) != 0 && !altReplaceState_.active) {
    bool isGroundReplace = (currentBrush_->getType() == BrushType::Ground);
    if (!isGroundReplace && currentBrush_->getType() == BrushType::Raw) {
      if (const auto *raw = dynamic_cast<const RawBrush *>(currentBrush_)) {
        const Domain::ItemType *type = raw->getCachedType();
        if (!type && clientData_) {
          type = clientData_->getItemTypeByServerId(raw->getItemId());
        }
        isGroundReplace = type && type->isGround();
      }
    }
    if (isGroundReplace) {
      altReplaceState_ = Types::captureAltGroundReplaceState(
          registry_, map_->getTile(*geometricDragStart_));
    }
  }
  return paintRecordedPositions(tiles.drawTiles, latchedModifiers, false, endPos);
}

std::vector<Domain::Position>
BrushController::getLinePositions(const Domain::Position &from,
                                  const Domain::Position &to) const {
  std::vector<Domain::Position> positions;
  int32_t x0 = from.x, y0 = from.y;
  const int32_t x1 = to.x, y1 = to.y;
  const int16_t z = from.z;
  const int32_t dx = std::abs(x1 - x0);
  const int32_t dy = -std::abs(y1 - y0);
  const int32_t sx = x0 < x1 ? 1 : -1;
  const int32_t sy = y0 < y1 ? 1 : -1;
  int32_t err = dx + dy;

  while (true) {
    positions.push_back({x0, y0, z});
    if (x0 == x1 && y0 == y1) break;
    const int32_t e2 = 2 * err;
    if (e2 >= dy) {
      if (x0 == x1) break;
      err += dy;
      x0 += sx;
    }
    if (e2 <= dx) {
      if (y0 == y1) break;
      err += dx;
      y0 += sy;
    }
  }
  return positions;
}

} // namespace MapEditor::Brushes
