#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "Core/FlatHashMap.h"
#include "Domain/Position.h"
#include "Domain/Search/MissingGroundRules.h"

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class Chunk;
class ChunkedMap;
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
class ItemDefinitionStore;
class IZoneStore;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Search {

/**
 * Stateful tile classifier and evaluator for "Find Missing Grounds" and
 * "Show Missing Ground" (1:1 port of RME Redux missing_ground_tile.cpp).
 *
 * Pre-builds:
 * - A compact uint16_t-indexed item role byte table encoding
 *   {Wall, Carpet, Table, Border, OptionalBorder, BlockingBarrier,
 *    WalkableGround} from BrushRegistry + ItemDefinitionStore.
 * - A flat hash set of packed town temple positions from ChunkedMap::getTowns().
 *
 * All const evaluation methods are 100% thread-safe with zero shared mutable
 * state so fork-join search workers and overlays can query concurrently.
 */
class MissingGroundClassifier {
public:
  struct MissingGroundHit {
    Domain::Position position{};
    Domain::Search::MissingGroundReason reason =
        Domain::Search::MissingGroundReason::None;
  };

  MissingGroundClassifier() = default;
  MissingGroundClassifier(
      const Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *item_store,
      const ::MapEditor::Brushes::BrushRegistry *brush_registry = nullptr);

  void prepare(const Domain::ChunkedMap &map,
               const Domain::ItemDefinitionStore *item_store,
               const ::MapEditor::Brushes::BrushRegistry *brush_registry = nullptr);

  /**
   * Refreshes town temple positions and zone store pointer without rebuilding
   * the item role table (lightweight reuse for viewport overlays).
   */
  void refreshMapMetadata(const Domain::ChunkedMap &map);

  void reset() noexcept;

  [[nodiscard]] bool
  isPreparedFor(const Domain::ItemDefinitionStore *item_store,
                const ::MapEditor::Brushes::BrushRegistry *brush_registry) const noexcept {
    return prepared_ && item_store_ == item_store &&
           brush_registry_ == brush_registry;
  }

  [[nodiscard]] Domain::Search::MissingGroundRoleFlags
  classifyTile(const Domain::Tile &tile) const noexcept;

  [[nodiscard]] Domain::Search::MissingGroundRoleFlags
  classifyTile(const Domain::Tile *tile) const noexcept;

  /**
   * Fast neighbor-only classification returning the subset of role flags
   * inspected on adjacent tiles (HasGround, OpenFloor, HasWall, Barrier).
   */
  [[nodiscard]] Domain::Search::MissingGroundRoleFlags
  classifyNeighborTile(const Domain::Tile *tile) const noexcept;

  [[nodiscard]] Domain::Search::MissingGroundRoleFlags
  classifyNeighbor(const Domain::ChunkedMap &map,
                   const Domain::Position &pos) const noexcept;

  [[nodiscard]] Domain::Search::MissingGroundReason
  evaluateTile(const Domain::ChunkedMap &map, const Domain::Position &pos,
               const Domain::Tile *tile) const noexcept;

  [[nodiscard]] Domain::Search::MissingGroundReason
  evaluateTileWithRole(
      const Domain::ChunkedMap &map, const Domain::Position &pos,
      Domain::Search::MissingGroundRoleFlags self_role) const noexcept;

  /**
   * Evaluates all 32x32 tiles of chunk (cx, cy, z) using a stack-allocated
   * 34x34 halo role cache (zero heap allocations, const & thread-safe).
   * Sets bit (ty * 32 + tx) in out_mask[bit >> 6] for every flagged tile,
   * including unallocated (nullptr) OccludedBehindBarrier voids.
   * Returns true if at least one tile in the chunk is flagged.
   */
  [[nodiscard]] bool
  evaluateChunkMask(const Domain::ChunkedMap &map, int32_t cx, int32_t cy,
                    int16_t z,
                    std::array<uint64_t, 16> &out_mask) const noexcept;

  /**
   * Evaluates chunk (cx, cy, z) using a stack-allocated 34x34 halo role cache
   * and appends all missing ground hits (with exact reasons) to out_hits.
   * When include_cross_chunk_voids is true, also probes unallocated upstream
   * void tiles across the chunk's north/west borders for barriers on row/col 0.
   */
  void evaluateChunkHits(const Domain::ChunkedMap &map, int32_t cx, int32_t cy,
                         int16_t z, std::vector<MissingGroundHit> &out_hits,
                         bool include_cross_chunk_voids = true) const;

  /**
   * Probes the 3 upstream positions (-1, 0), (0, -1), (-1, -1) relative to a
   * barrier tile when the upstream tile is unallocated (nullptr) and within map
   * bounds, appending any triggered hits to out_hits.
   */
  void probeUpstreamVoids(
      const Domain::ChunkedMap &map, const Domain::Position &barrier_pos,
      Domain::Search::MissingGroundRoleFlags barrier_role,
      std::vector<MissingGroundHit> &out_hits) const;

  void probeUpstreamVoids(const Domain::ChunkedMap &map,
                          const Domain::Position &barrier_pos,
                          const Domain::Tile *barrier_tile,
                          std::vector<MissingGroundHit> &out_hits) const;

  [[nodiscard]] bool
  isTownTemplePosition(const Domain::Position &pos) const noexcept;

private:
  static constexpr int32_t kHaloDim = 34;
  using HaloRoleGrid =
      std::array<Domain::Search::MissingGroundRoleFlags, kHaloDim * kHaloDim>;

  struct ChunkBounds {
    int64_t base_wx = 0;
    int64_t base_wy = 0;
    int64_t limit_x = 0;
    int64_t limit_y = 0;
    int32_t tx_begin = 0;
    int32_t tx_end = 0;
    int32_t ty_begin = 0;
    int32_t ty_end = 0;

    [[nodiscard]] bool contains(int64_t wx, int64_t wy) const noexcept {
      return wx >= 0 && wx < limit_x && wy >= 0 && wy < limit_y;
    }
  };

  enum ItemRoleBits : uint8_t {
    kRoleNone = 0,
    kRoleWall = 1u << 0,
    kRoleCarpet = 1u << 1,
    kRoleTable = 1u << 2,
    kRoleBorder = 1u << 3,
    kRoleOptionalBorder = 1u << 4,
    kRoleBlockingBarrier = 1u << 5,
    kRoleWalkableGround = 1u << 6,
    kRoleResolved = 1u << 7,
  };

  [[nodiscard]] const Domain::ItemType *
  resolveItemType(const Domain::Item &item) const noexcept;
  [[nodiscard]] uint8_t
  computeItemRoleBits(uint32_t server_id,
                      const Domain::ItemType *type) const noexcept;
  [[nodiscard]] uint8_t
  lookupItemRoles(uint32_t server_id,
                  const Domain::ItemType *type) const noexcept;
  [[nodiscard]] uint8_t
  lookupNeighborItemRoles(const Domain::Item &item) const noexcept;
  [[nodiscard]] Domain::Search::MissingGroundRoleFlags
  classifyTileWithZoneStore(const Domain::Tile &tile,
                            const Domain::IZoneStore *zone_store) const noexcept;

  [[nodiscard]] ChunkBounds
  fillChunkHaloGrid(const Domain::ChunkedMap &map, int32_t cx, int32_t cy,
                    int16_t z,
                    std::array<const Domain::Chunk *, 9> &out_neighbors,
                    HaloRoleGrid &out_grid) const noexcept;

  void probeCrossChunkBorderVoids(
      const Domain::ChunkedMap &map, int16_t z, const ChunkBounds &bounds,
      const std::array<const Domain::Chunk *, 9> &neighbors,
      const HaloRoleGrid &grid,
      std::vector<MissingGroundHit> &out_hits) const;

  const Domain::ItemDefinitionStore *item_store_ = nullptr;
  const ::MapEditor::Brushes::BrushRegistry *brush_registry_ = nullptr;
  const Domain::IZoneStore *zone_store_ = nullptr;
  bool prepared_ = false;
  std::vector<uint8_t> item_roles_;
  Core::FlatHashSet<uint64_t> town_temple_positions_;
};

} // namespace MapEditor::Services::Search
