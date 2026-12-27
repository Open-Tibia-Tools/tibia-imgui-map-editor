#pragma once

#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Properties {

/**
 * BE-1: Incremental map-wide Unique ID collision index (per EditorSession).
 * Tracks all Unique IDs >= 1000 across direct tile items AND recursive
 * container children, updating in O(items-on-tile) per mutated tile.
 */
class PropertyUniquenessIndex {
public:
  struct UidOccurrence {
    Domain::Position pos{};
    uint64_t instance_id = 0;

    [[nodiscard]] bool
    operator==(const UidOccurrence &) const noexcept = default;
  };

  PropertyUniquenessIndex() = default;

  void rebuild(const Domain::ChunkedMap &map);
  void ensureBuilt(const Domain::ChunkedMap &map);
  void invalidate() noexcept;

  [[nodiscard]] bool isBuilt() const noexcept { return built_; }

  void onTileMutated(const Domain::ChunkedMap &map,
                     const Domain::Position &pos);
  void onTilesMutated(const Domain::ChunkedMap &map,
                      std::span<const Domain::Position> positions);

  /**
   * Returns the lexicographically smallest conflicting position owning `uid`,
   * excluding the item at `(exclude_pos, exclude_instance_id)` and any entry
   * whose non-zero `instance_id` appears in `excluded_instance_ids`.
   * Returns std::nullopt if the index is not built, uid < 1000, or no conflict.
   */
  [[nodiscard]] std::optional<Domain::Position>
  findConflict(uint16_t uid, const Domain::Position &exclude_pos,
               uint64_t exclude_instance_id = 0,
               std::span<const uint64_t> excluded_instance_ids = {}) const noexcept;

  [[nodiscard]] size_t countOccurrences(uint16_t uid) const noexcept;
  [[nodiscard]] size_t trackedUniqueIdCount() const noexcept {
    return uid_occurrences_.size();
  }
  [[nodiscard]] std::vector<Domain::Position>
  getPositionsForUid(uint16_t uid) const;

private:
  void indexTile(const Domain::Tile &tile);
  void indexItemTree(const Domain::Item &item, const Domain::Position &pos,
                     std::vector<uint16_t> &tile_uid_list);
  void removeTileEntries(const Domain::Position &pos);

  std::unordered_map<uint16_t, std::vector<UidOccurrence>> uid_occurrences_;
  std::unordered_map<Domain::Position, std::vector<uint16_t>> tile_uids_;
  bool built_ = false;
};

} // namespace MapEditor::Services::Properties
