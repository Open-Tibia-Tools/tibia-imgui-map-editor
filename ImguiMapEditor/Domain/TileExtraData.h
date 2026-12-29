#pragma once

#include "Core/BrushId.h"
#include "Creature.h"
#include "Spawn.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace MapEditor {
namespace Domain {

enum class TileFlag : uint32_t;
struct InvalidZoneState;

/**
 * Lazily allocated metadata for rare per-tile editor properties (brush owner
 * IDs, house exits, spawns, creatures, opaque OTBM payloads).
 * Keeps hot Tile instances compact (<= 120 bytes) for large maps.
 */
struct TileExtraData {
  Core::BrushId ground_brush_id = Core::InvalidBrushId;
  Core::BrushId optional_border_brush_id = Core::InvalidBrushId;
  Core::BrushId spawn_brush_id = Core::InvalidBrushId;
  Core::BrushId npc_spawn_brush_id = Core::InvalidBrushId;
  Core::BrushId creature_brush_id = Core::InvalidBrushId;
  Core::BrushId npc_brush_id = Core::InvalidBrushId;
  Core::BrushId house_brush_id = Core::InvalidBrushId;
  Core::BrushId house_exit_brush_id = Core::InvalidBrushId;
  std::vector<uint32_t> house_exit_ids;
  Core::BrushId waypoint_brush_id = Core::InvalidBrushId;
  Core::BrushId protection_zone_brush_id = Core::InvalidBrushId;
  Core::BrushId no_pvp_brush_id = Core::InvalidBrushId;
  Core::BrushId no_logout_brush_id = Core::InvalidBrushId;
  Core::BrushId pvp_zone_brush_id = Core::InvalidBrushId;
  Core::BrushId refresh_brush_id = Core::InvalidBrushId;

  std::unique_ptr<Spawn> spawn;
  std::unique_ptr<Creature> monster;
  std::unique_ptr<Creature> npc;
  std::unique_ptr<InvalidZoneState> opaque_data;

  TileExtraData();
  ~TileExtraData();
  TileExtraData(TileExtraData &&) noexcept;
  TileExtraData &operator=(TileExtraData &&) noexcept;
  TileExtraData(const TileExtraData &) = delete;
  TileExtraData &operator=(const TileExtraData &) = delete;

  // House exit metadata
  [[nodiscard]] bool isHouseExit() const noexcept {
    return !house_exit_ids.empty();
  }
  [[nodiscard]] bool hasHouseExit(uint32_t house_id) const noexcept;
  [[nodiscard]] bool addHouseExitId(uint32_t house_id);
  [[nodiscard]] bool removeHouseExitId(uint32_t house_id);
  [[nodiscard]] bool clearHouseExitIds() noexcept;
  [[nodiscard]] uint32_t primaryHouseExitId() const noexcept {
    return house_exit_ids.empty() ? 0u : house_exit_ids.front();
  }
  [[nodiscard]] static const std::vector<uint32_t> &
  emptyHouseExitIds() noexcept;

  // Zone flag brush IDs
  [[nodiscard]] Core::BrushId getZoneBrushId(TileFlag flag) const noexcept;
  void setZoneBrushId(TileFlag flag, Core::BrushId brush_id) noexcept;

  // Opaque OTBM payload & unknown map flags
  [[nodiscard]] bool hasOpaqueContent() const noexcept;
  [[nodiscard]] bool mergeOpaqueMapFlags(uint32_t current_known_flags,
                                         uint32_t raw_flags,
                                         uint32_t unknown_bits);

  // Creatures & spawns
  [[nodiscard]] bool hasSerializableEntities() const noexcept {
    return spawn != nullptr || monster != nullptr || npc != nullptr;
  }
  [[nodiscard]] uint8_t getCreatureCount() const noexcept {
    return static_cast<uint8_t>((monster != nullptr ? 1u : 0u) +
                                (npc != nullptr ? 1u : 0u));
  }
  [[nodiscard]] const Creature *
  findCreatureByInstanceId(uint64_t instance_id) const noexcept;
  [[nodiscard]] Creature *
  findCreatureByInstanceId(uint64_t instance_id) noexcept;
  void clearSpawn() noexcept;
  std::unique_ptr<Spawn> takeSpawn() noexcept;
  void setCreatureSlot(bool is_npc, std::unique_ptr<Creature> creature) noexcept;
  std::unique_ptr<Creature> takeCreature(bool is_npc) noexcept;
  uint8_t clearAllCreatures() noexcept;

  // Deep clone & null-safe structural equality
  [[nodiscard]] std::unique_ptr<TileExtraData> clone() const;
  [[nodiscard]] static bool hasSameState(const TileExtraData *lhs,
                                         const TileExtraData *rhs);
};

} // namespace Domain
} // namespace MapEditor
