#pragma once

#include "Brushes/Core/IBrush.h"
#include "Core/FlatHashMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Domain/Tile.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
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
} // namespace MapEditor::Services

namespace MapEditor::Services::Preview {

/**
 * Per-tile incremental diff state accumulated during an active live-mutating
 * brush stroke (comparing t=0 pre-stroke HistoryManager snapshot vs live
 * ChunkedMap tile).
 */
struct ActiveStrokeTile {
  Domain::Position pos{};
  PreviewItemRole ground_role = PreviewItemRole::ContextExisting;
  std::vector<PreviewItemRole> item_roles; // 1:1 parallel with live tile->getItems()
  PreviewItemRole monster_role = PreviewItemRole::ContextExisting;
  PreviewItemRole npc_role = PreviewItemRole::ContextExisting;

  // Populated on Erase strokes only: t=0 entities removed from the live tile
  // (resolved with ItemType* / display Outfit when ClientDataService is bound).
  std::optional<Domain::Item> removed_ground;
  std::vector<Domain::Item> removed_items;
  std::optional<Domain::Creature> removed_monster;
  std::optional<Domain::Creature> removed_npc;

  bool is_primary_footprint = false;
  bool is_deleted_to_void = false;
  bool has_primary = false;    // any Primary or AutoBorderDelta on live tile
  bool has_autoborder = false; // any AutoBorderDelta on live tile
  bool has_alert = false;      // any removed entity or is_deleted_to_void

  [[nodiscard]] PreviewItemRole creatureRole(bool is_npc) const noexcept {
    return is_npc ? npc_role : monster_role;
  }
  [[nodiscard]] const std::optional<Domain::Creature> &
  removedCreature(bool is_npc) const noexcept {
    return is_npc ? removed_npc : removed_monster;
  }
};

/**
 * Two-tier session-scoped tracker for active live-mutating brush strokes:
 *
 * - Tier 0 (O(newly-touched), zero TileSnapshot deserialization): maintains
 *   Domain::ChunkTileMask bitsets (`touched_mask_`, `painted_mask_`) filtered
 *   by HistoryManager's O(1) pre-stroke visual content hashes, enabling fast
 *   GPU tile-mask LOD overlays at low zoom or >1024 visible tiles.
 * - Tier 1 (lazy on-demand materialization via non-const findTile()): decodes
 *   t=0 Tile snapshots via TileSnapshot::restoreFromBytes() ONLY for visible
 *   tiles queried at close-up zoom (>= 25%, <= 1024 visible tiles).
 */
class ActiveStrokeDiffTracker {
public:
  [[nodiscard]] static bool
  supportsBrushType(::MapEditor::Brushes::BrushType type) noexcept;

  void beginStroke(::MapEditor::Brushes::BrushType brushType, bool isEraseStroke,
                   const Domain::ChunkedMap *map,
                   const Domain::History::HistoryManager *history,
                   const ClientDataService *clientData);

  void markPaintedPosition(const Domain::Position &pos);
  void setPaintedPositions(std::span<const Domain::Position> painted);
  void onTilesMutated(std::span<const Domain::Position> changedPositions,
                      std::span<const Domain::Position> newlyPainted = {});
  void clearTouchedPositions(std::span<const Domain::Position> positions);

  void endStroke() noexcept;
  void clear() noexcept { endStroke(); }

  // Tier-0 spatial bitmask (O(1), always up to date, zero deserialization).
  [[nodiscard]] const Domain::ChunkTileMask &getTouchedMask() const noexcept {
    return touched_mask_;
  }

  [[nodiscard]] bool isActive() const noexcept { return active_; }
  [[nodiscard]] bool hasChanges() const noexcept {
    return active_ && !touched_mask_.empty();
  }
  [[nodiscard]] bool hasAnyPrimary() const noexcept;
  [[nodiscard]] bool hasAnyAlert() const noexcept;
  [[nodiscard]] bool isEraseStroke() const noexcept { return is_erase_stroke_; }
  [[nodiscard]] ::MapEditor::Brushes::BrushType getBrushType() const noexcept {
    return brush_type_;
  }
  [[nodiscard]] bool useClosedOuterSilhouette() const noexcept {
    return brush_type_ == ::MapEditor::Brushes::BrushType::Carpet;
  }
  [[nodiscard]] bool useSameDiagWallCutout() const noexcept {
    return brush_type_ == ::MapEditor::Brushes::BrushType::Wall;
  }
  [[nodiscard]] uint64_t getRevision() const noexcept {
    return stroke_diff_revision_;
  }
  [[nodiscard]] size_t tileCount() const noexcept {
    return touched_mask_.tileCount();
  }

  // Lazy Tier-1 lookup: materializes `pos` on demand into pointer-stable storage.
  [[nodiscard]] const ActiveStrokeTile *findTile(const Domain::Position &pos);

  // Pure const lookup of an already-materialized tile (never mutates cache).
  [[nodiscard]] const ActiveStrokeTile *
  findCachedTile(const Domain::Position &pos) const noexcept;

  [[nodiscard]] bool hasTargetsInChunk(int32_t cx, int32_t cy,
                                       int16_t z) const noexcept;
  [[nodiscard]] bool hasWorldBounds() const noexcept {
    return !touched_mask_.empty();
  }
  [[nodiscard]] Domain::Position getWorldMinTile() const noexcept {
    return touched_mask_.getMinTile();
  }
  [[nodiscard]] Domain::Position getWorldMaxTile() const noexcept {
    return touched_mask_.getMaxTile();
  }
  [[nodiscard]] Domain::Position getFirstTouchedTile() const noexcept {
    return first_touched_tile_;
  }

private:
  [[nodiscard]] std::optional<const Domain::Tile *>
  getOrLoadBeforeTile(const Domain::Position &pos);
  [[nodiscard]] bool buildTileDiff(const Domain::Position &pos,
                                   const Domain::Tile *before,
                                   ActiveStrokeTile &out) const;
  void materializeTile(const Domain::Position &pos);
  void upsertCachedTile(ActiveStrokeTile &&tile);
  bool eraseCachedTile(const Domain::Position &pos);
  void refreshFirstTouchedTile() noexcept;
  void bumpRevision() noexcept;

  bool active_ = false;
  bool is_erase_stroke_ = false;
  bool has_first_touched_ = false;
  ::MapEditor::Brushes::BrushType brush_type_ =
      ::MapEditor::Brushes::BrushType::Placeholder;

  const Domain::ChunkedMap *map_ = nullptr;
  const Domain::History::HistoryManager *history_ = nullptr;
  const ClientDataService *client_data_ = nullptr;

  uint64_t stroke_diff_revision_ = 1u;
  Domain::Position first_touched_tile_{0, 0, 0};

  Domain::ChunkTileMask touched_mask_;
  Domain::ChunkTileMask painted_mask_;
  Domain::ChunkTileMask dirty_mask_;

  // Pointer-stable Tier-1 materialized cache (never reallocates existing slots).
  std::deque<ActiveStrokeTile> tiles_;
  Core::FlatHashMap<uint64_t, size_t> pos_to_slot_;
  Core::FlatHashMap<uint64_t, std::unique_ptr<Domain::Tile>> before_tiles_;
  size_t primary_tile_count_ = 0u;
  size_t alert_tile_count_ = 0u;
};

} // namespace MapEditor::Services::Preview
