#pragma once

#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Services {

enum class ParitySeverity : uint8_t {
  Info = 0,
  Warning = 1,
  Error = 2,
};

[[nodiscard]] constexpr std::string_view
paritySeverityLabel(ParitySeverity severity) noexcept {
  switch (severity) {
  case ParitySeverity::Error:
    return "Error";
  case ParitySeverity::Warning:
    return "Warning";
  case ParitySeverity::Info:
    return "Info";
  }
  return "Info";
}

enum class ParityRuleId : uint16_t {
  IncompatibleItemAttributes = 0, // P0-03 / P0-05: desc/podium/tier/duration/serverId>65535/generic/opaque lossy on save
  CanaryAttributeMapUnsafe,       // #59: overflowed aid/uid > 65535 or empty/__world.* custom keys in AttrMap (128)
  ZeroTileHouse,                  // P0-09: house with 0 live tiles (aborts Houses::loadHousesXML)
  SpawnTimeBelowMinimum,          // P0-11: spawntime < rules.min_spawn_time_sec (10s TFS / 1s Canary)
  HouseTileDroppedItem,           // P0-14: movable (TFS/Canary) or bed/trashholder (Canary) dropped on HOUSETILE
  DeprecatedItem,                 // P0-15: ItemGroup::Deprecated under TFS/SRV (aborts map load)
  InvalidHeaderItemsVersion,      // P0-17: header items_major/minor or OTBM version rejected by target family
  TileStackOverflow,              // P0-18: > 10 visible things (ground + items + creature)
  InvalidItemId,                  // P1-04: unknown/unregistered item ID (type == nullptr) or invalid OTBM item
  DuplicateGroundItem,            // P1-04: additional ground-typed item placed in Tile::items_
  OtbmV1Deprecated,               // P1-06: OTBM V1 (raw = 0) deprecation/compatibility warning
  GzipUnsupportedOnTfs,           // P1-09: compress_gzip == true under TFS/SRV
  InvalidZoneConfiguration,       // P1-12: reserved "default" zone name, undefined zone ID, or inactive/mismatched zone store
  DeEquipTransformItem,           // P1-28: item with transformDeEquipTo rewritten on server load
  ZeroClientIdItem,               // P1-28: item with clientId == 0 hidden under Canary strict rendering
  FlagOnlyTile,                   // P1-29: tile with flags/zones/house but no ground and no items under Canary
  EmptySpawnRegion,               // P2-08: spawn radius containing 0 creatures
  OversizedString,                // P2-10: OTBM string >= 8192 bytes (Canary) or > 65535 bytes (wire limit)
  UnsafeStringBytes,              // P2-10: raw 0xFD..0xFF bytes in OTBM strings under Canary
  InvalidTownMetadata,            // P2-10: empty town name or (0,0,0)/invalid temple position
};

[[nodiscard]] constexpr std::string_view
parityRuleCode(ParityRuleId rule) noexcept {
  switch (rule) {
  case ParityRuleId::IncompatibleItemAttributes: return "P0-03";
  case ParityRuleId::CanaryAttributeMapUnsafe:   return "P0-04";
  case ParityRuleId::ZeroTileHouse:              return "P0-09";
  case ParityRuleId::SpawnTimeBelowMinimum:      return "P0-11";
  case ParityRuleId::HouseTileDroppedItem:       return "P0-14";
  case ParityRuleId::DeprecatedItem:             return "P0-15";
  case ParityRuleId::InvalidHeaderItemsVersion:  return "P0-17";
  case ParityRuleId::TileStackOverflow:          return "P0-18";
  case ParityRuleId::InvalidItemId:              return "P1-04";
  case ParityRuleId::DuplicateGroundItem:        return "P1-04";
  case ParityRuleId::OtbmV1Deprecated:           return "P1-06";
  case ParityRuleId::GzipUnsupportedOnTfs:       return "P1-09";
  case ParityRuleId::InvalidZoneConfiguration:   return "P1-12";
  case ParityRuleId::DeEquipTransformItem:       return "P1-28";
  case ParityRuleId::ZeroClientIdItem:           return "P1-28";
  case ParityRuleId::FlagOnlyTile:               return "P1-29";
  case ParityRuleId::EmptySpawnRegion:           return "P2-08";
  case ParityRuleId::OversizedString:            return "P2-10";
  case ParityRuleId::UnsafeStringBytes:          return "P2-10";
  case ParityRuleId::InvalidTownMetadata:        return "P2-10";
  }
  return "PARITY";
}

[[nodiscard]] constexpr std::string_view
parityRuleLabel(ParityRuleId rule) noexcept {
  switch (rule) {
  case ParityRuleId::IncompatibleItemAttributes: return "Lossy Item Attributes";
  case ParityRuleId::CanaryAttributeMapUnsafe:   return "Unsafe AttributeMap Entry";
  case ParityRuleId::ZeroTileHouse:              return "Zero-Tile House";
  case ParityRuleId::SpawnTimeBelowMinimum:      return "Spawn Time Below Minimum";
  case ParityRuleId::HouseTileDroppedItem:       return "Dropped House Tile Item";
  case ParityRuleId::DeprecatedItem:             return "Deprecated Item";
  case ParityRuleId::InvalidHeaderItemsVersion:  return "Invalid Header Version";
  case ParityRuleId::TileStackOverflow:          return "Tile Stack Overflow (>10)";
  case ParityRuleId::InvalidItemId:              return "Unknown Item ID";
  case ParityRuleId::DuplicateGroundItem:        return "Duplicate Ground Item";
  case ParityRuleId::OtbmV1Deprecated:           return "OTBM V1 Compatibility";
  case ParityRuleId::GzipUnsupportedOnTfs:       return "GZIP Unsupported on TFS";
  case ParityRuleId::InvalidZoneConfiguration:   return "Invalid Zone Configuration";
  case ParityRuleId::DeEquipTransformItem:       return "De-Equip Transform Item";
  case ParityRuleId::ZeroClientIdItem:           return "Invisible Item (clientId=0)";
  case ParityRuleId::FlagOnlyTile:               return "Flag-Only Tile";
  case ParityRuleId::EmptySpawnRegion:           return "Empty Spawn Region";
  case ParityRuleId::OversizedString:            return "Oversized OTBM String";
  case ParityRuleId::UnsafeStringBytes:          return "Unsafe 0xFD..0xFF String";
  case ParityRuleId::InvalidTownMetadata:        return "Town Metadata Warning";
  }
  return "Parity Issue";
}

struct ParityIssue {
  uint32_t id = 0;
  ParityRuleId rule = ParityRuleId::IncompatibleItemAttributes;
  ParitySeverity severity = ParitySeverity::Warning;
  std::optional<Domain::Position> position;
  uint32_t entity_id = 0; // House ID, Town ID, Zone ID, or Item Server ID
  std::string message;    // ASCII-safe human-readable summary
  bool can_auto_fix = false;
};

struct TileParityMarker {
  int32_t x = 0;
  int32_t y = 0;
  int16_t z = 0;
  ParitySeverity worst_severity = ParitySeverity::Warning;
  uint16_t error_count = 0;
  uint16_t warning_count = 0;
};

struct ParityScanStats {
  size_t chunks_total = 0;
  size_t chunks_rescanned = 0;
  size_t chunks_reused = 0;
  size_t chunks_purged = 0;
  double scan_time_ms = 0.0;
};

struct ParityScanReport {
  std::vector<ParityIssue> issues;
  size_t error_count = 0;
  size_t warning_count = 0;
  size_t info_count = 0;
  size_t fixable_count = 0;
  ParityScanStats stats;

  [[nodiscard]] bool hasErrors() const noexcept { return error_count > 0u; }
  [[nodiscard]] bool hasWarnings() const noexcept { return warning_count > 0u; }
  [[nodiscard]] bool empty() const noexcept { return issues.empty(); }
};

struct ParityFixResult {
  size_t issues_fixed = 0;
  size_t items_modified = 0;
  size_t houses_removed = 0;
  bool map_properties_changed = false;
  std::vector<Domain::Position> affected_positions;

  [[nodiscard]] bool anyChanged() const noexcept {
    return issues_fixed > 0u || items_modified > 0u || houses_removed > 0u ||
           map_properties_changed;
  }
};

enum class FormatChangeImpactCategory : uint8_t {
  AutoAdapted = 0,
  LossyOnSave = 1,
  RequiresConvertedCopy = 2,
};

struct FormatChangeImpact {
  FormatChangeImpactCategory category = FormatChangeImpactCategory::AutoAdapted;
  std::string code;
  std::string message; // ASCII-safe summary for MapPropertiesPanel
  size_t affected_count = 0;
};

struct FormatChangeAnalysis {
  std::vector<FormatChangeImpact> auto_adapted;
  std::vector<FormatChangeImpact> lossy_on_save;
  std::vector<FormatChangeImpact> requires_converted_copy;

  // Quantitative breakdown for Wave 4 UI controls and badges
  size_t fluid_item_count = 0;
  size_t lossy_desc_count = 0;
  size_t lossy_podium_count = 0;
  size_t lossy_tier_count = 0;
  size_t lossy_duration_count = 0;
  size_t lossy_custom_attr_count = 0;
  size_t lossy_server_id_overflow_count = 0;
  size_t lossy_tfs_zone_tile_count = 0;
  size_t lossy_canary_zone_tile_count = 0;
  size_t lossy_split_spawn_creature_count = 0;
  size_t ambiguous_client_to_server_count = 0;
  size_t catalog_ambiguous_client_id_count = 0;

  bool id_space_changed = false;
  bool workspace_tab_conflict = false;
  bool header_items_upgraded = false;
  bool gzip_changed = false;
  bool otbm_version_changed = false;
  bool fluid_mapping_changed = false;
  bool spawn_mode_changed = false;

  [[nodiscard]] bool hasBlockers() const noexcept {
    return !requires_converted_copy.empty();
  }
  [[nodiscard]] bool hasWarnings() const noexcept {
    return !lossy_on_save.empty();
  }
  [[nodiscard]] bool hasAnyImpact() const noexcept {
    return !auto_adapted.empty() || !lossy_on_save.empty() ||
           !requires_converted_copy.empty();
  }
};

} // namespace MapEditor::Services
