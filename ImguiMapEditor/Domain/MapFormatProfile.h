#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace MapEditor::Domain {

enum class SpawnStorageMode : uint8_t {
  Unified,         // Single *-spawn.xml (<spawns>), no weight/alternatives/npc_radius
  SplitMonsterNpc  // Pair *-monster.xml + *-npc.xml, weight/alternatives/npc_radius
};

enum class MapContainerFormat : uint8_t {
  Otbm = 0,
  Sec = 1,
};

// Open identifier so future 3rd zone systems never require modifying core headers.
// Empty string "" represents "no zone system".
using ZoneSystemId = std::string;

namespace ZoneSystems {
inline constexpr std::string_view kNone = "";
inline constexpr std::string_view kCanary = "canary";
inline constexpr std::string_view kTfs = "tfs";
} // namespace ZoneSystems

struct MapFormatProfile {
  uint32_t otbm_version = 2; // OTBM container version index (0=V1 .. 4=V5)
  SpawnStorageMode spawn_mode = SpawnStorageMode::Unified;
  ZoneSystemId zone_system_id;
  MapContainerFormat container_format = MapContainerFormat::Otbm;

  [[nodiscard]] bool hasZones() const noexcept { return !zone_system_id.empty(); }
  [[nodiscard]] bool usesSplitSpawns() const noexcept {
    return spawn_mode == SpawnStorageMode::SplitMonsterNpc;
  }
  [[nodiscard]] bool supportsCreatureWeights() const noexcept {
    return usesSplitSpawns();
  }
  [[nodiscard]] bool supportsCreatureAlternatives() const noexcept {
    return usesSplitSpawns();
  }
  [[nodiscard]] bool supportsSeparateNpcRadius() const noexcept {
    return usesSplitSpawns();
  }

  [[nodiscard]] bool
  isIntentCompatibleWith(const MapFormatProfile &other) const noexcept {
    return spawn_mode == other.spawn_mode &&
           zone_system_id == other.zone_system_id;
  }

  // When opening a second map inside a locked workspace:
  // - Spawn storage mode must match strictly.
  // - An unzoned map may open inside a zoned workspace (inheriting an empty
  //   store of the workspace's zone system), whereas mismatched zone systems
  //   or a zoned map inside an unzoned workspace are rejected.
  [[nodiscard]] bool
  isSecondMapCompatibleWith(const MapFormatProfile &workspace_intent) const noexcept {
    if (spawn_mode != workspace_intent.spawn_mode) {
      return false;
    }
    if (zone_system_id == workspace_intent.zone_system_id) {
      return true;
    }
    return zone_system_id.empty() && workspace_intent.hasZones();
  }

  bool operator==(const MapFormatProfile &) const = default;
};

} // namespace MapEditor::Domain
