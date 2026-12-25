#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "Core/FlatHashMap.h"
#include "Domain/Position.h"

namespace MapEditor::Domain {
class ChunkedMap;
class ItemDefinitionStore;
namespace Search {
struct SearchSessionState;
} // namespace Search
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Services::Search {

/**
 * Incrementally reconciles an open SearchSessionState against mutated map tiles
 * in O(mutated_tiles) time without rescanning the map.
 *
 * Tracks live items, nested container items, creatures, spawns, and synthetic
 * MissingGround tiles by (entity_instance_id, packed position):
 * - Moves update SearchResultEntry::position and keep any active canvas pulse
 *   following the entity without restarting its animation epoch.
 * - Property edits refresh UID/AID/text/teleport/container/creature metadata.
 * - Deletions (or fixed MissingGround tiles) mark entries is_removed = true
 *   and dismiss an active canvas pulse targeting that entity.
 * - Undo/Redo restores preserved entity_instance_ids and automatically clears
 *   is_removed when an entity reappears on a mutated tile.
 */
class SearchResultLiveTracker {
public:
  SearchResultLiveTracker() = default;
  ~SearchResultLiveTracker() = default;

  /**
   * Reconciles search results and active canvas pulse against mutated_positions.
   * Returns true if any entry or pulse target was updated.
   */
  bool reconcileMutatedTiles(
      Domain::Search::SearchSessionState &state, const Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *item_store,
      const Services::ClientDataService *client_data,
      std::span<const Domain::Position> mutated_positions);

  /**
   * Reconciles all currently tracked result positions and active canvas pulse
   * after bulk map-wide operations (cleanup, borderizeMap, randomizeMap).
   * Runs in O(tracked_entries) time without scanning the entire map.
   */
  bool reconcileTrackedEntries(
      Domain::Search::SearchSessionState &state, const Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *item_store,
      const Services::ClientDataService *client_data);

private:
  struct EntryRef {
    uint32_t group_index = 0;
    uint32_t entry_index = 0;

    [[nodiscard]] constexpr bool
    operator==(const EntryRef &) const noexcept = default;
  };

  void ensureIndex(const Domain::Search::SearchSessionState &state);
  void moveEntryInPositionIndex(EntryRef ref, const Domain::Position &old_pos,
                                const Domain::Position &new_pos);

  const Domain::Search::SearchSessionState *indexed_state_ = nullptr;
  uint64_t indexed_results_version_ = 0;
  size_t indexed_group_count_ = 0;
  Core::FlatHashMap<uint64_t, std::vector<EntryRef>> id_index_;
  Core::FlatHashMap<uint64_t, std::vector<EntryRef>> pos_index_;
};

} // namespace MapEditor::Services::Search
