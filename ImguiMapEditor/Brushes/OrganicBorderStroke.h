#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class ChunkTileMask;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {
namespace Autoborder {
class AutoborderEngine;
struct AutoborderScratch;
struct PlacementIntent;
} // namespace Autoborder
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

class BrushRegistry;
class IBrushSettings;
class IPreviewSession;
class StrokeFootprintRasterizer;

/**
 * Owns Border-Art stamp state and coordinates experimental Border-Art,
 * Smart Auto-Feathering strokes, and preview seed stepping/auto-reroll.
 */
class OrganicBorderStroke {
public:
  struct FeatherContext {
    Domain::ChunkedMap *map = nullptr;
    Domain::History::HistoryManager *history = nullptr;
    const BrushRegistry *registry = nullptr;
    const IBrushSettings *settings = nullptr;
    IPreviewSession *previewService = nullptr;
    Services::Autoborder::AutoborderEngine *autoborderEngine = nullptr;
    Services::Autoborder::AutoborderScratch *autoborderScratch = nullptr;
    StrokeFootprintRasterizer *rasterizer = nullptr;
    const Domain::ChunkTileMask *paintedMask = nullptr;
    IBrush *activeBrush = nullptr;
    uint32_t strokeModifiers = 0;
    DrawContext baseDrawContext{};
    DrawContext::AltGroundReplaceState *altReplaceState = nullptr;
    std::function<void(const Domain::Position &)> markPainted;
    std::function<void(Services::Autoborder::PlacementIntent &)>
        populateStrokeScope;
    std::function<void(const std::vector<Domain::Position> &)> onTilesMutated;
  };

  void reset() noexcept { stampCommitted_ = false; }
  [[nodiscard]] bool hasCommittedStamp() const noexcept {
    return stampCommitted_;
  }

  struct BorderArtOptions {
    bool eraseMode = false;
    bool geometricDragActive = false;
    bool ignoreGeometricDrag = false;
  };

  [[nodiscard]] static bool
  isBorderArtActive(const IBrush *activeBrush,
                    const IBrushSettings *settings,
                    uint32_t modifiers,
                    const BorderArtOptions &opts) noexcept;

  [[nodiscard]] static bool
  isSmartAutoFeatherActive(const Domain::ChunkedMap *map,
                           const IBrush *activeBrush,
                           const IBrushSettings *settings,
                           uint32_t modifiers, bool eraseMode,
                           bool geometricDragActive) noexcept;

  void paintBorderArtClick(
      const Domain::Position &center, uint32_t modifiers,
      const IBrushSettings *settings,
      IPreviewSession *previewService,
      const std::function<bool(const Domain::Position &, uint32_t)>
          &paintFootprint);

  void continueBorderArtStroke(
      const Domain::Position &pos, uint32_t modifiers,
      const IBrushSettings *settings,
      IPreviewSession *previewService,
      const std::function<bool(const Domain::Position &, uint32_t)>
          &paintFootprint);

  void continueSmartAutoFeatherStroke(
      const FeatherContext &ctx,
      std::span<const Domain::Position> linePositions,
      const Domain::Position &pos);

  [[nodiscard]] static bool
  isSeedSteppingActive(const IBrush *activeBrush,
                       const IPreviewSession *previewService,
                       const IBrushSettings *settings) noexcept;

  [[nodiscard]] static bool
  canStepPreviewSeedBack(const IBrush *activeBrush,
                         const IPreviewSession *previewService,
                         const IBrushSettings *settings) noexcept;

  static bool stepPreviewSeed(const IBrush *activeBrush,
                              IPreviewSession *previewService,
                              const IBrushSettings *settings,
                              int delta);

  static void
  maybeRerollFeatheringSeed(const IBrush *activeBrush,
                            IPreviewSession *previewService,
                            const IBrushSettings *settings,
                            bool eraseMode, uint32_t modifiers);

private:
  bool stampCommitted_ = false;
};

} // namespace MapEditor::Brushes
