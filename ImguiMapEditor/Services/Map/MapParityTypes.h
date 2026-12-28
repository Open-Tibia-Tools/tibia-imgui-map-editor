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
  IncompatibleItemAttributes = 0, // desc/podium/tier/duration/serverId>65535/opaque lossy on save
  ZeroTileHouse,                  // house with 0 live tiles (aborts Houses::loadHousesXML)
  SpawnTimeBelowMinimum,          // spawntime < rules.min_spawn_time_sec (minimum 10s globally)
  HouseTileDroppedItem,           // movable (TFS/Canary) or bed/trashholder (Canary) dropped on HOUSETILE
  DeprecatedItem,                 // ItemGroup::Deprecated under TFS/SRV (aborts map load)
  InvalidHeaderItemsVersion,      // header items_major/minor or OTBM version rejected by target family
  TileStackOverflow,              // > 10 visible things (ground + items + creature)
  InvalidItemId,                  // unknown/unregistered item ID (type == nullptr) or invalid OTBM item
  DuplicateGroundItem,            // additional ground-typed item placed in Tile::items_
  OtbmV1Deprecated,               // OTBM V1 (raw = 0) deprecation/compatibility warning
  GzipUnsupportedOnTfs,           // compress_gzip == true under TFS/SRV
  InvalidZoneConfiguration,       // reserved "default" zone name, undefined zone ID, or inactive/mismatched zone store
  DeEquipTransformItem,           // item with transformDeEquipTo rewritten on server load
  ZeroClientIdItem,               // item with clientId == 0 hidden under Canary strict rendering
  FlagOnlyTile,                   // tile with flags/zones/house but no ground and no items under Canary
  EmptySpawnRegion,               // spawn radius containing 0 creatures
  OversizedString,                // OTBM string >= 8192 bytes (Canary) or > 65535 bytes (wire limit)
  UnsafeStringBytes,              // raw 0xFD..0xFF bytes in OTBM strings under Canary
  InvalidTownMetadata,            // empty town name or (0,0,0)/invalid temple position
  MixedMonsterNpcSpawn,           // Canary/Crystal monster spawn containing/sharing NPCs
};

[[nodiscard]] constexpr std::string_view
parityRuleCode(ParityRuleId rule) noexcept {
  switch (rule) {
  case ParityRuleId::IncompatibleItemAttributes: return "P0-03";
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
  case ParityRuleId::MixedMonsterNpcSpawn:       return "PARITY-SPAWN";
  }
  return "PARITY";
}

[[nodiscard]] constexpr std::string_view
parityRuleLabel(ParityRuleId rule) noexcept {
  switch (rule) {
  case ParityRuleId::IncompatibleItemAttributes: return "Lossy Item Attributes";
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
  case ParityRuleId::MixedMonsterNpcSpawn:       return "Mixed Monster/NPC Spawn";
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

struct ParityScanStats {
  size_t chunks_total = 0;
  size_t chunks_rescanned = 0;
  size_t chunks_reused = 0;
  size_t chunks_purged = 0;
  double scan_time_ms = 0.0;
};

struct ParityScanReport {
  uint64_t revision = 0;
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
           map_properties_changed || !affected_positions.empty();
  }
};

} // namespace MapEditor::Services
