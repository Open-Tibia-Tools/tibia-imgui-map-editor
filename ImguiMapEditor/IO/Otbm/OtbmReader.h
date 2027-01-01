#pragma once
#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Domain/OtbmVersion.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {

namespace Domain {
class ItemDefinitionStore;
}

namespace IO {
class ZoneCodecRegistry;

/**
 * OTBM node types
 */
enum class OtbmNode : uint8_t {
  RootHeader = 0,
  RootV1 = 1,
  MapData = 2,
  TileArea = 4,
  Tile = 5,
  Item = 6,
  Spawns = 9,
  SpawnArea = 10,
  Monster = 11,
  Towns = 12,
  Town = 13,
  HouseTile = 14,
  Waypoints = 15,
  Waypoint = 16,
  TileZone = 19
};

[[nodiscard]] constexpr bool isOtbmRootNodeType(uint8_t type) noexcept {
  return type == static_cast<uint8_t>(OtbmNode::RootHeader) ||
         type == static_cast<uint8_t>(OtbmNode::RootV1);
}

/**
 * OTBM attribute types
 */
enum class OtbmAttribute : uint8_t {
  Description = 1,
  ExtFile = 2,
  TileFlags = 3,
  ActionId = 4,
  UniqueId = 5,
  Text = 6,
  Desc = 7,
  TeleportDest = 8,
  Item = 9,
  DepotId = 10,
  ExtSpawnFile = 11,
  RuneCharges = 12,
  ExtHouseFile = 13,
  HouseDoorId = 14,
  Count = 15,
  Duration = 16,
  DecayingState = 17,
  WrittenDate = 18,
  WrittenBy = 19,
  SleeperGuid = 20,
  SleepStart = 21,
  Charges = 22,
  ExtSpawnNpcFile = 23,
  ExtZoneFile = 24,
  // IDs 25-39 reserved
  PodiumOutfit = 40,
  Tier = 41
};

/**
 * OTBM tile flags
 */
enum class OtbmTileFlag : uint32_t {
  None = 0,
  Protection = 1 << 0,
  Deprecated = 1 << 1,
  NoPvp = 1 << 2,
  NoLogout = 1 << 3,
  PvpZone = 1 << 4,
  Refresh = 1 << 5,
  ZoneBrush = 1 << 6 // OTAcademy/TFS inline zone ID list flag (0x0040)
};

/**
 * OTBM format versions (canonical enum lives in Domain/OtbmVersion.h).
 */
using Domain::OtbmVersion;

/**
 * Version info from OTBM file header
 */
struct OtbmVersionInfo {
  uint32_t raw_version = 0;
  uint32_t otbm_version = 0;
  uint32_t client_version_major = 0;
  uint32_t client_version_minor = 0;
  uint32_t client_version = 0;

  uint16_t width = 0;
  uint16_t height = 0;
  bool is_compressed = false;
  std::string description;
  std::vector<std::string> descriptions;
  std::string spawn_file;
  std::string monster_file;
  std::string npc_file;
  std::string house_file;
  std::string zone_file;
  bool has_ext_spawn_npc_file = false;
  bool has_ext_zone_file = false;

  [[nodiscard]] uint32_t displayVersion() const noexcept {
    return otbm_version <= Domain::kOtbmVersionMax ? otbm_version + 1
                                                   : otbm_version;
  }
};

/**
 * Result of OTBM header parsing
 */
struct OtbmResult {
  bool success = false;
  std::string error;
  std::vector<std::string> warnings;

  OtbmVersionInfo version;
  bool is_compressed = false;
  std::string spawn_file;
  std::string monster_file;
  std::string npc_file;
  std::string house_file;
  std::string zone_file;
  bool saw_canary_tile_zones = false;
  bool saw_tfs_tile_zones = false;
  std::vector<std::string> seen_custom_zone_systems;

  size_t tile_count = 0;
  size_t item_count = 0;
  size_t town_count = 0;
  size_t waypoint_count = 0;
};

/**
 * Result of full OTBM parsing with map ownership.
 * Transfers ownership immediately - caller receives the map directly.
 */
struct OtbmReadResult {
  std::unique_ptr<Domain::ChunkedMap> map; // Ownership transferred to caller
  bool success = false;
  bool cancelled = false;
  std::string error;
  std::vector<std::string> warnings;

  OtbmVersionInfo version;
  bool is_compressed = false;
  std::string spawn_file;
  std::string monster_file;
  std::string npc_file;
  std::string house_file;
  std::string zone_file;
  bool saw_canary_tile_zones = false;
  bool saw_tfs_tile_zones = false;
  std::vector<std::string> seen_custom_zone_systems;

  size_t tile_count = 0;
  size_t item_count = 0;
  size_t optional_border_tiles = 0;
  size_t town_count = 0;
  size_t waypoint_count = 0;
};

/**
 * Progress callback
 */
using OtbmProgressCallback =
    std::function<void(int percent, const std::string &status)>;

/**
 * Optional configuration for OTBM reading.
 */
struct OtbmReadOptions {
  const Domain::ItemDefinitionStore *client_data = nullptr;
  std::optional<Domain::EffectiveFormatRules> rules;
  const ZoneCodecRegistry *zone_codecs = nullptr;
  OtbmProgressCallback progress;
  std::function<bool()> is_cancelled;
};

/**
 * OTBM map file reader (delegates full reads to OtbmFastReader).
 */
class OtbmReader {
public:
  /**
   * Read complete OTBM file and return map with ownership.
   */
  static OtbmReadResult read(const std::filesystem::path &path,
                             const Domain::ItemDefinitionStore *client_data = nullptr,
                             OtbmProgressCallback progress = nullptr,
                             const ZoneCodecRegistry *zone_codecs = nullptr);

  /**
   * Read complete OTBM file using explicit options (including EffectiveFormatRules).
   */
  static OtbmReadResult read(const std::filesystem::path &path,
                             const OtbmReadOptions &options);

  /**
   * Read only the header for version detection.
   */
  static OtbmResult readHeader(const std::filesystem::path &path);

private:
  OtbmReader() = delete;
};

} // namespace IO
} // namespace MapEditor
