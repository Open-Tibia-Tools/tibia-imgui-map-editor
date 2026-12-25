#pragma once

#include "Brushes/BrushDragShapes.h"
#include "Domain/Position.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
namespace Preview {
class PreviewService;
}
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

class IBrush;
class SpawnBrush;

/**
 * Owns Shift+Drag geometric shape and SpawnRect drag-sizing stroke state,
 * live preview overrides, and geometric drag cursor badge formatting.
 */
class GeometricDragStroke {
public:
  void begin(bool enableGeometricDrag) noexcept;
  void reset(Services::Preview::PreviewService *previewService) noexcept;

  [[nodiscard]] bool isGeometricActive() const noexcept {
    return geometricActive_;
  }

  void continueGeometric(
      const IBrush *activeBrush, const Domain::Position &pos, bool eraseMode,
      const Services::BrushSettingsService *settings,
      Services::Preview::PreviewService *previewService,
      const std::function<void(const Domain::Position &)> &onFirstAnchor);

  bool finishGeometric(
      const IBrush *activeBrush, bool eraseMode,
      const Services::BrushSettingsService *settings,
      Services::Preview::PreviewService *previewService,
      const std::function<void(const Domain::Position &)> &onLatchAlt,
      const std::function<bool(std::span<const Domain::Position>,
                               const Domain::Position &)> &onApplyTiles);

  void continueSpawnRect(
      const Domain::Position &pos, uint32_t strokeModifiers, bool eraseMode,
      const std::optional<Domain::Position> &lastStrokePos,
      const Services::BrushSettingsService *settings,
      Services::Preview::PreviewService *previewService,
      const std::function<void(const Domain::Position &)> &onPaintSingle,
      const std::function<void(const Domain::Position &)> &onEraseSingle);

  bool finishSpawnRect(
      uint32_t strokeModifiers, Domain::ChunkedMap *map,
      Domain::History::HistoryManager *history, SpawnBrush *spawnBrush,
      const Services::BrushSettingsService *settings,
      Services::Preview::PreviewService *previewService,
      const DrawContext &drawCtx,
      const std::function<void(const Domain::Position &)> &onPlaced,
      bool hasPriorPainted);

  [[nodiscard]] std::optional<BrushCursorBadge>
  getCursorBadge() const noexcept;

private:
  bool geometricActive_ = false;
  std::optional<Domain::Position> geometricStart_;
  std::optional<Domain::Position> geometricCurrent_;
  std::optional<Domain::Position> spawnStart_;
  std::optional<Domain::Position> spawnCurrent_;
  std::string cachedBadgeText_;
  uint32_t cachedBadgeAccent_ = 0xFF82E1FFu;
};

} // namespace MapEditor::Brushes
