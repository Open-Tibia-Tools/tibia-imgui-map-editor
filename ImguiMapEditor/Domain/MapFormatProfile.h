#pragma once

#include "Domain/FluidColorMap.h"
#include "Domain/OtbmVersion.h"
#include <cstdint>
#include <string>
#include <string_view>

namespace MapEditor::Domain {

enum class ServerFamily : uint8_t {
  Tfs = 0,     // TFS / OTB family (7.x - 10.98+, including TFS-ZONES)
  Canary = 1,  // Canary / Protobuf family (uncompressed, AttributeMap 128)
  Crystal = 2, // Crystal / Protobuf family (GZIP compressed, strict 9-attr)
  Srv = 3,     // SRV / .sec family (items.srv + sector files)
};

enum class FormatDetectionSource : uint8_t {
  ExplicitUser,       // Explicitly configured in New Map / Map Properties
  DetectedFromFile,   // Detected from opened map header/bytes
  InferredFromClient, // Inferred from active ClientVersion
};

enum class SpawnStorageMode : uint8_t {
  Unified,         // Single *-spawn.xml (<spawns>), no weight/alternatives/npc_radius
  SplitMonsterNpc  // Pair *-monster.xml + *-npc.xml, weight/alternatives/npc_radius
};

enum class MapContainerFormat : uint8_t {
  Otbm = 0,
  Sec = 1,
};

// Open identifier so future zone systems never require modifying core headers.
// Empty string "" represents "no zone system".
using ZoneSystemId = std::string;

namespace ZoneSystems {
inline constexpr std::string_view kNone = "";
inline constexpr std::string_view kCanary = "canary";
inline constexpr std::string_view kTfs = "tfs";
} // namespace ZoneSystems

namespace SpawnCodecs {
inline constexpr std::string_view kTfsUnified = "tfs-unified";
inline constexpr std::string_view kCanarySplit = "canary-split";
} // namespace SpawnCodecs

struct MapFormatProfile {
  ServerFamily server_family = ServerFamily::Tfs;
  FormatDetectionSource source = FormatDetectionSource::InferredFromClient;
  MapContainerFormat container_format = MapContainerFormat::Otbm;
  OtbmVersion otbm_version = OtbmVersion::V3;
  bool compress_gzip = false;
  bool use_attribute_map = false;
  SpawnStorageMode spawn_mode = SpawnStorageMode::Unified;
  std::string spawn_codec_id = std::string(SpawnCodecs::kTfsUnified);
  ZoneSystemId zone_system_id;
  FluidMapping fluid_mapping = FluidMapping::Tfs;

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

  // ADR-05: When opening a second map inside a locked workspace:
  // - Locks only spawn_mode and zone_system_id (never compress_gzip or use_attribute_map).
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
