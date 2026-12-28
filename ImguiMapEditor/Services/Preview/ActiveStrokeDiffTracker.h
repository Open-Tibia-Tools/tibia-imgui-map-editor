#pragma once

#include "Brushes/Core/IBrush.h"
#include "Core/FlatHashMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstddef>
#include <cstdint>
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

  uint64_t live_content_hash = 0u;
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
  [[nodiscard]] bool equalsForDiff(const ActiveStrokeTile &other) const noexcept;
};

/**
 * Session-scoped incremental diff tracker for active live-mutating brush
 * strokes (Ground, Border, Wall, WallDecoration, Table, Carpet, OptionalBorder,
 * Raw, Doodad, Door, Creature, Eraser).
 *
 * Lazily deserializes each touched tile's immutable t=0 TileSnapshot from
 * HistoryManager at most once per stroke, then incrementally re-diffs only
 * newly mutated tiles against live ChunkedMap so Modern silhouettes stay
 * seamlessly merged from mouse-down to mouse-up with zero per-step O(N) scans.
 */
class ActiveStrokeDiffTracker {
public:
  [[nodiscard]] static bool supportsBrushType(::MapEditor::Brushes::BrushType type) noexcept;

  void beginStroke(::MapEditor::Brushes::BrushType brushType, bool isEraseStroke,
                   const Domain::ChunkedMap *map,
                   const Domain::History::HistoryManager *history,
                   const ClientDataService *clientData);

  void markPaintedPosition(const Domain::Position &pos);
  void setPaintedPositions(std::span<const Domain::Position> painted);
  void onTilesMutated(std::span<const Domain::Position> changedPositions,
                      std::span<const Domain::Position> newlyPainted = {});

  void endStroke() noexcept;
  void clear() noexcept { endStroke(); }

  [[nodiscard]] bool isActive() const noexcept { return active_; }
  [[nodiscard]] bool hasChanges() const noexcept { return !tiles_.empty(); }
  [[nodiscard]] bool hasAnyPrimary() const noexcept {
    return primary_tile_count_ > 0u;
  }
  [[nodiscard]] bool hasAnyAlert() const noexcept {
    return alert_tile_count_ > 0u;
  }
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
  [[nodiscard]] size_t tileCount() const noexcept { return tiles_.size(); }
  [[nodiscard]] std::span<const ActiveStrokeTile> getTiles() const noexcept {
    return tiles_;
  }
  [[nodiscard]] const ActiveStrokeTile *
  findTile(const Domain::Position &pos) const noexcept;
  [[nodiscard]] bool hasTargetsInChunk(int32_t cx, int32_t cy,
                                       int16_t z) const noexcept;
  [[nodiscard]] bool hasWorldBounds() const noexcept { return !tiles_.empty(); }
  [[nodiscard]] Domain::Position getWorldMinTile() const noexcept {
    return world_min_tile_;
  }
  [[nodiscard]] Domain::Position getWorldMaxTile() const noexcept {
    return world_max_tile_;
  }
  [[nodiscard]] Domain::Position getFirstTouchedTile() const noexcept {
    return first_touched_tile_;
  }

private:
  struct ItemKey {
    uint32_t server_id = 0;
    uint16_t subtype = 0;
    [[nodiscard]] bool operator==(const ItemKey &) const noexcept = default;
  };

  struct BeforeTileState {
    bool had_content = false;
    std::optional<ItemKey> ground_key;
    std::vector<ItemKey> item_keys;
    // Full resolved copies populated only on Erase strokes for alert rasterization.
    std::optional<Domain::Item> ground_item;
    std::vector<Domain::Item> items;
    std::optional<Domain::Creature> monster;
    std::optional<Domain::Creature> npc;
  };

  [[nodiscard]] const BeforeTileState *
  getOrLoadBeforeState(const Domain::Position &pos);
  [[nodiscard]] bool buildTileDiff(const Domain::Position &pos,
                                   const BeforeTileState &before,
                                   ActiveStrokeTile &out) const;
  bool upsertTile(ActiveStrokeTile &&tile);
  bool eraseTile(const Domain::Position &pos);
  void recomputeBounds() noexcept;
  void bumpRevision() noexcept;

  bool active_ = false;
  bool is_erase_stroke_ = false;
  ::MapEditor::Brushes::BrushType brush_type_ = ::MapEditor::Brushes::BrushType::Placeholder;

  const Domain::ChunkedMap *map_ = nullptr;
  const Domain::History::HistoryManager *history_ = nullptr;
  const ClientDataService *client_data_ = nullptr;

  uint64_t stroke_diff_revision_ = 1u;
  size_t primary_tile_count_ = 0u;
  size_t alert_tile_count_ = 0u;
  Domain::Position first_touched_tile_{0, 0, 0};
  Domain::Position world_min_tile_{0, 0, 0};
  Domain::Position world_max_tile_{0, 0, 0};

  std::vector<ActiveStrokeTile> tiles_;
  Core::FlatHashMap<uint64_t, size_t> pos_to_index_;
  Core::FlatHashMap<uint64_t, uint32_t> touched_chunks_;
  Core::FlatHashSet<uint64_t> painted_positions_;
  Core::FlatHashMap<uint64_t, BeforeTileState> before_cache_;
};

} // namespace MapEditor::Services::Preview
