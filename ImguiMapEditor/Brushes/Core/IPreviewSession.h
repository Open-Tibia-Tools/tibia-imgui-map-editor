#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class IClientDataProvider;
class Tile;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

class BrushRegistry;
class IBrushSettings;

struct BrushPreviewRequest {
  const IBrush *brush = nullptr;
  const IBrushSettings *settings = nullptr;
  const Domain::ChunkedMap *map = nullptr;
  const BrushRegistry *registry = nullptr;
  const Domain::IClientDataProvider *clientData = nullptr;
  std::optional<std::pair<uint32_t, size_t>> doodadSeedState;
};

struct WallPushPullPreviewTile {
  Domain::Position position;
  const Domain::Tile *after = nullptr;
};

struct WallPushPullPreviewSnapshot {
  bool valid = false;
  Domain::Position origin{0, 0, 0};
  std::span<const Domain::Position> placedPositions;
  std::span<const Domain::Position> removedPositions;
  std::span<const WallPushPullPreviewTile> tiles;
};

/**
 * Narrow session-scoped preview contract consumed by Brushes/ controllers and
 * stroke handlers, decoupling Brushes/ from concrete Services::Preview types.
 */
class IPreviewSession {
public:
  virtual ~IPreviewSession() = default;

  virtual void clearPreview() noexcept = 0;
  virtual void invalidate() = 0;
  virtual void rerollSeed() = 0;
  virtual bool stepSeedHistory(int delta) = 0;
  [[nodiscard]] virtual bool canStepSeedBack() const noexcept = 0;
  [[nodiscard]] virtual std::optional<uint32_t> getCurrentSeed() const = 0;

  virtual bool applySeedState(uint32_t nonce, size_t variation) = 0;
  virtual void setLatchedAltReplace(
      std::optional<DrawContext::AltGroundReplaceState> state) = 0;
  virtual void
  setCustomFootprintOverride(std::vector<Domain::Position> positions) = 0;
  virtual void clearCustomFootprintOverride() = 0;
  virtual void setSpawnDragOverride(const Domain::Position &center,
                                    int radius) = 0;
  virtual void clearSpawnDragOverride() = 0;

  virtual bool installBrushPreview(const BrushPreviewRequest &request) = 0;
  virtual bool
  updateWallPushPullPreview(const WallPushPullPreviewSnapshot &snapshot,
                            bool installIfAbsent) = 0;

  virtual void
  beginActiveStroke(BrushType brushType, bool eraseMode,
                    const Domain::ChunkedMap *map,
                    const Domain::History::HistoryManager *history,
                    const Domain::IClientDataProvider *clientData) = 0;
  virtual void endActiveStroke() = 0;
  virtual void markActiveStrokePaintedPosition(const Domain::Position &pos) = 0;
  virtual void setActiveStrokePaintedPositions(
      std::span<const Domain::Position> painted) = 0;
  virtual void notifyActiveStrokeTilesMutated(
      std::span<const Domain::Position> changedPositions,
      std::span<const Domain::Position> newlyPainted = {}) = 0;
  virtual void clearActiveStrokeTouchedPositions(
      std::span<const Domain::Position> positions) = 0;

protected:
  IPreviewSession() = default;
  IPreviewSession(const IPreviewSession &) = default;
  IPreviewSession &operator=(const IPreviewSession &) = default;
  IPreviewSession(IPreviewSession &&) = default;
  IPreviewSession &operator=(IPreviewSession &&) = default;
};

/**
 * Narrow app-scoped preview factory contract consumed by BrushSelectionState.
 */
class IBrushPreviewFactory {
public:
  virtual ~IBrushPreviewFactory() = default;

  virtual bool installPreview(IPreviewSession &session,
                              const BrushPreviewRequest &request) = 0;
};

} // namespace MapEditor::Brushes
