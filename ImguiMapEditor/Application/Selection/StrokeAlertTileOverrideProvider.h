#pragma once

#include "Core/Config.h"
#include "Core/FlatHashMap.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
} // namespace Domain

namespace Services {
class ClientDataService;
namespace Preview {
class ActiveStrokeDiffTracker;
} // namespace Preview
} // namespace Services

namespace AppLogic {

/**
 * Silhouette-only ITileOverrideProvider combining live surviving map entities
 * (ContextExisting occluders) with erased t=0 Doomed entities from
 * ActiveStrokeDiffTracker. NEVER passed to TerrainPass.
 */
class StrokeAlertTileOverrideProvider final
    : public Domain::ITileOverrideProvider {
public:
  struct Entry {
    Domain::Position pos{};
    Domain::Tile tile;
    bool ground_is_doomed = false;
    bool monster_is_doomed = false;
    bool npc_is_doomed = false;
    uint32_t flags_offset = 0u;
    uint32_t flags_count = 0u;
  };

  void clear() noexcept;

  void rebuild(const Domain::ChunkedMap &map,
               const Domain::ITileOverrideProvider *replace_overrides,
               const Services::ClientDataService *client_data,
               const Services::Preview::ActiveStrokeDiffTracker &tracker,
               std::span<const Domain::Position> alert_positions);

  [[nodiscard]] bool isActive() const noexcept { return !entries_.empty(); }
  [[nodiscard]] const Entry *
  findEntry(const Domain::Position &pos) const noexcept;
  [[nodiscard]] bool isItemDoomed(const Entry &entry,
                                  uint32_t stack_index) const noexcept;

  // Domain::ITileOverrideProvider
  [[nodiscard]] bool hasOverridesInChunk(int32_t chunk_x, int32_t chunk_y,
                                         int16_t floor_z) const noexcept override;
  [[nodiscard]] const Domain::Tile *
  findOverrideTile(int32_t x, int32_t y, int16_t z) const noexcept override;
  [[nodiscard]] Domain::TileOverrideView
  resolveOverride(int32_t x, int32_t y, int16_t z) const noexcept override;
  void collectOverrideChunks(
      int32_t min_cx, int32_t min_cy, int32_t max_cx, int32_t max_cy,
      int16_t floor_z,
      std::vector<std::pair<int32_t, int32_t>> &out_chunks) const override;
  [[nodiscard]] uint64_t getOverrideRevision() const noexcept override {
    return revision_;
  }

private:
  static constexpr size_t kFloorCount =
      static_cast<size_t>(Config::Map::MAX_FLOOR - Config::Map::MIN_FLOOR + 1);

  std::vector<Entry> entries_;
  std::vector<uint8_t> item_doomed_flags_;
  Core::FlatHashMap<uint64_t, size_t> pos_to_index_;
  Core::FlatHashSet<uint64_t> chunk_keys_;
  std::array<std::vector<std::pair<int32_t, int32_t>>, kFloorCount>
      floor_chunks_;
  uint64_t revision_ = 1u;
};

} // namespace AppLogic
} // namespace MapEditor
