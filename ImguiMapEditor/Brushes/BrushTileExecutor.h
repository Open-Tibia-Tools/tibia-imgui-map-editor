#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/PlannedMutation.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
namespace Autoborder {
struct PlacementIntent;
}
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

class BrushSelectionState;
class BuiltinBrushSet;

/**
 * Owns AutoborderEngine and executes planned/direct single-tile, batch,
 * doodad, wall-like, and floor-below tile draw/erase mutations with history.
 */
class BrushTileExecutor {
public:
  using NotifyCallback =
      std::function<void(const std::vector<Domain::Position> &)>;

  struct StrokeFlags {
    bool active = false;
    bool eraseMode = false;
    bool geometricDragActive = false;
    uint32_t modifiers = 0;
  };

  BrushTileExecutor(BuiltinBrushSet &builtins, BrushSelectionState &selection,
                    Domain::ChunkTileMask &paintedMask,
                    DrawContext::AltGroundReplaceState &altReplaceState,
                    const NotifyCallback &onTilesMutated,
                    const StrokeFlags &strokeFlags) noexcept;

  void bindContext(Domain::ChunkedMap *map,
                   Domain::History::HistoryManager *history,
                   Services::ClientDataService *clientData) noexcept;

  [[nodiscard]] Services::Autoborder::AutoborderEngine &
  getAutoborderEngine() noexcept {
    return autoborderEngine_;
  }
  [[nodiscard]] Services::Autoborder::AutoborderScratch &
  getAutoborderScratch() noexcept {
    return autoborderScratch_;
  }

  [[nodiscard]] DrawContext createDrawContext(uint32_t modifiers,
                                              bool specialAction = false) const;

  void populateStrokeScope(Services::Autoborder::PlacementIntent &intent) const;

  bool paintRecordedPosition(const Domain::Position &pos, uint32_t modifiers,
                             bool specialAction = false);
  bool paintRecordedPositions(
      std::span<const Domain::Position> positions, uint32_t modifiers,
      bool specialAction = false,
      std::optional<Domain::Position> anchorPos = std::nullopt,
      bool positionsAlreadyFresh = false);
  void eraseRecordedPosition(const Domain::Position &pos);
  bool eraseRecordedPositions(std::span<const Domain::Position> positions,
                              bool positionsAlreadyFresh = false);
  void applyWallLikeBatch(std::vector<Domain::Position> batch,
                          const Domain::Position &anchor, bool protectWalls,
                          bool protectMountains, uint32_t previewSeed);
  void paintDoodadRecordedPosition(const Domain::Position &pos,
                                   uint32_t modifiers);
  void eraseDoodadRecordedPosition(const Domain::Position &pos,
                                   uint32_t modifiers);
  bool applyFloorBelowBatch(std::span<const Domain::Position> positions,
                            uint32_t modifiers);

private:
  void notifyMutated(
      const std::vector<Domain::Position> &positions,
      std::span<const Domain::Position> newlyPainted = {}) const;
  [[nodiscard]] std::vector<Domain::Position>
  dedupFreshPositions(std::span<const Domain::Position> positions) const;
  [[nodiscard]] Services::Autoborder::PlannedMutationResult
  tryApplyPlannedIntent(Services::Autoborder::PlacementIntent &intent);
  [[nodiscard]] uint32_t resolveDoodadSeed(const class DoodadBrush &brush,
                                           const Domain::Position &pos,
                                           bool forcePlace) const;
  [[nodiscard]] Services::Autoborder::PlacementIntent
  makePlacementIntent(Services::Autoborder::PlacementMode mode,
                      std::vector<Domain::Position> positions,
                      uint32_t modifiers, bool specialAction = false) const;
  [[nodiscard]] uint32_t buildDirectDrawSeed(
      const Services::Autoborder::PlacementIntent &intent) const noexcept;
  [[nodiscard]] bool applyStructureProtectionFilter(
      Services::Autoborder::PlacementIntent &intent) const;
  bool paintTileDirect(const Domain::Position &pos, uint32_t modifiers,
                       bool specialAction);
  bool applyDirectDrawBatch(Services::Autoborder::PlacementIntent &intent);
  bool applyDirectEraseTile(const Domain::Position &pos, const DrawContext &ctx,
                            std::vector<Domain::Position> &outDirty);

  BuiltinBrushSet &builtins_;
  BrushSelectionState &selection_;
  Domain::ChunkTileMask &paintedMask_;
  DrawContext::AltGroundReplaceState &altReplaceState_;
  const NotifyCallback &onTilesMutated_;
  const StrokeFlags &stroke_;

  Domain::ChunkedMap *map_ = nullptr;
  Domain::History::HistoryManager *history_ = nullptr;
  Services::ClientDataService *clientData_ = nullptr;

  Services::Autoborder::AutoborderEngine autoborderEngine_;
  Services::Autoborder::AutoborderScratch autoborderScratch_;
};

} // namespace MapEditor::Brushes
