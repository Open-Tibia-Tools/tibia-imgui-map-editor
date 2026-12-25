#include "GeometricDragStroke.h"

#include "Brushes/Types/SpawnBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Preview/SpawnPreviewProvider.h"
#include <format>

namespace MapEditor::Brushes {

void GeometricDragStroke::begin(bool enableGeometricDrag) noexcept {
  geometricActive_ = enableGeometricDrag;
  geometricStart_.reset();
  geometricCurrent_.reset();
  spawnStart_.reset();
  spawnCurrent_.reset();
  cachedBadgeText_.clear();
  cachedBadgeAccent_ = 0xFF82E1FFu;
}

void GeometricDragStroke::reset(
    Services::Preview::PreviewService *previewService) noexcept {
  if (previewService) {
    previewService->clearCustomFootprintOverride();
    if (auto *spawnPreview =
            dynamic_cast<Services::Preview::SpawnPreviewProvider *>(
                previewService->getProvider())) {
      spawnPreview->clearDragOverride();
    }
  }
  begin(false);
}

void GeometricDragStroke::continueGeometric(
    const IBrush *activeBrush, const Domain::Position &pos, bool eraseMode,
    const Services::BrushSettingsService *settings,
    Services::Preview::PreviewService *previewService,
    const std::function<void(const Domain::Position &)> &onFirstAnchor) {
  if (!activeBrush) {
    return;
  }
  if (!geometricStart_.has_value()) {
    geometricStart_ = pos;
    if (onFirstAnchor) {
      onFirstAnchor(*geometricStart_);
    }
  }
  geometricCurrent_ = pos;
  const auto shape =
      settings ? settings->getBrushShape() : Services::BrushShape::Square;
  const auto tiles =
      computeGeometricDragTiles(*activeBrush, shape, *geometricStart_, pos);
  if (previewService) {
    previewService->setCustomFootprintOverride(tiles.drawTiles);
  }
  const auto metrics = computeGeometricDragMetrics(
      *activeBrush, shape, *geometricStart_, *geometricCurrent_);
  cachedBadgeText_ =
      std::format("{}x{} ({}){}", metrics.width, metrics.height,
                  metrics.tileCount, eraseMode ? " [Erase]" : "");
  cachedBadgeAccent_ = eraseMode ? 0xFFFF6E6Eu : 0xFF82E1FFu;
}

bool GeometricDragStroke::finishGeometric(
    const IBrush *activeBrush, bool /*eraseMode*/,
    const Services::BrushSettingsService *settings,
    Services::Preview::PreviewService *previewService,
    const std::function<void(const Domain::Position &)> &onLatchAlt,
    const std::function<bool(std::span<const Domain::Position>,
                             const Domain::Position &)> &onApplyTiles) {
  if (previewService) {
    previewService->clearCustomFootprintOverride();
  }
  if (!activeBrush || !geometricStart_.has_value() || !onApplyTiles) {
    return false;
  }
  const Domain::Position endPos =
      geometricCurrent_.has_value() ? *geometricCurrent_ : *geometricStart_;
  const auto shape =
      settings ? settings->getBrushShape() : Services::BrushShape::Square;
  const auto tiles =
      computeGeometricDragTiles(*activeBrush, shape, *geometricStart_, endPos);
  if (tiles.drawTiles.empty()) {
    return false;
  }
  if (onLatchAlt) {
    onLatchAlt(*geometricStart_);
  }
  return onApplyTiles(tiles.drawTiles, endPos);
}

void GeometricDragStroke::continueSpawnRect(
    const Domain::Position &pos, uint32_t strokeModifiers, bool eraseMode,
    const std::optional<Domain::Position> &lastStrokePos,
    const Services::BrushSettingsService *settings,
    Services::Preview::PreviewService *previewService,
    const std::function<void(const Domain::Position &)> &onPaintSingle,
    const std::function<void(const Domain::Position &)> &onEraseSingle) {
  if (eraseMode) {
    if (lastStrokePos.has_value() && lastStrokePos->z == pos.z) {
      for (const auto &p : computeBresenhamLine(*lastStrokePos, pos)) {
        if (onEraseSingle) {
          onEraseSingle(p);
        }
      }
    } else if (onEraseSingle) {
      onEraseSingle(pos);
    }
    return;
  }

  if ((strokeModifiers & Modifiers::Shift) == 0) {
    if (!spawnStart_.has_value()) {
      spawnStart_ = pos;
      spawnCurrent_ = pos;
      if (onPaintSingle) {
        onPaintSingle(pos);
      }
    }
    return;
  }

  if (!spawnStart_.has_value()) {
    spawnStart_ = pos;
  }
  spawnCurrent_ = pos;
  const auto [center, radius] =
      computeSpawnDragRect(*spawnStart_, *spawnCurrent_, settings);
  if (previewService) {
    if (auto *spawnPreview =
            dynamic_cast<Services::Preview::SpawnPreviewProvider *>(
                previewService->getProvider())) {
      spawnPreview->setDragOverride(center, radius);
    }
  }
}

bool GeometricDragStroke::finishSpawnRect(
    uint32_t strokeModifiers, Domain::ChunkedMap *map,
    Domain::History::HistoryManager *history, SpawnBrush *spawnBrush,
    const Services::BrushSettingsService *settings,
    Services::Preview::PreviewService *previewService,
    const DrawContext &drawCtx,
    const std::function<void(const Domain::Position &)> &onPlaced,
    bool hasPriorPainted) {
  if (previewService) {
    if (auto *spawnPreview =
            dynamic_cast<Services::Preview::SpawnPreviewProvider *>(
                previewService->getProvider())) {
      spawnPreview->clearDragOverride();
    }
  }
  if ((strokeModifiers & Modifiers::Shift) == 0) {
    return hasPriorPainted;
  }
  if (!spawnStart_.has_value() || !map || !history || !spawnBrush) {
    return false;
  }
  const Domain::Position endPos =
      spawnCurrent_.has_value() ? *spawnCurrent_ : *spawnStart_;
  const auto [center, radius] =
      computeSpawnDragRect(*spawnStart_, endPos, settings);
  if (!spawnBrush->canDraw(*map, center)) {
    return false;
  }
  history->recordTileBefore(center, map->getTile(center));
  Domain::Tile *tile = map->getOrCreateTile(center);
  if (!tile || !spawnBrush->drawWithRadius(*map, tile, drawCtx, radius)) {
    return false;
  }
  if (onPlaced) {
    onPlaced(center);
  }
  return true;
}

std::optional<BrushCursorBadge>
GeometricDragStroke::getCursorBadge() const noexcept {
  if (!geometricActive_ || cachedBadgeText_.empty()) {
    return std::nullopt;
  }
  return BrushCursorBadge{.text = cachedBadgeText_,
                          .accentColorArgb = cachedBadgeAccent_};
}

} // namespace MapEditor::Brushes
