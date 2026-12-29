#pragma once
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace MapEditor::Domain::History {

/**
 * Stateless binary serializer/deserializer for undo/redo tile deltas.
 * Serializes directly into HistoryManager/HistoryEntry contiguous arenas
 * without per-tile heap allocations.
 */
class TileSnapshot {
public:
  /**
   * Append serialized tile bytes directly into `out` (appends 0 bytes when
   * `tile == nullptr`).
   */
  static void captureInto(const Tile *tile, const Position &pos,
                          std::vector<uint8_t> &out);

  /**
   * Clear `out` (retaining capacity) and serialize `tile` directly into it.
   */
  static void captureRaw(const Tile *tile, const Position &pos,
                         std::vector<uint8_t> &out);

  /**
   * Restore tile directly from a serialized byte span (empty span -> nullptr).
   */
  [[nodiscard]] static std::unique_ptr<Tile>
  restoreFromBytes(std::span<const uint8_t> bytes);

  /**
   * Fast O(tile items) order-independent 64-bit hash of visually diffable tile
   * content (ground server_id/subtype, multiset of item server_id/subtype, and
   * monster/npc identity+outfit). Empty tiles and nullptr produce the same hash.
   */
  [[nodiscard]] static uint64_t
  computeVisualContentHash(const Tile *tile) noexcept;
};

} // namespace MapEditor::Domain::History
