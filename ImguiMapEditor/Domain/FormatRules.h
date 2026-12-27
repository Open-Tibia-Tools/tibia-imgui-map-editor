#pragma once

#include "Domain/BitmaskEnum.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/MapFormatProfile.h"
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace MapEditor::Domain {

enum class ItemDefPrecedence : uint8_t {
  TfsOtb,         // OTB + XML: gameplay/wire flags; DAT: visuals only
  CanaryProtobuf, // appearances.dat + XML: flags + wareId/wrapkit/proficiency
  Srv,            // items.srv + visual DAT
  DatOnly,        // Fallback when no OTB/Protobuf/SRV metadata is loaded
};

enum class TileAttrParserMode : uint8_t {
  Loop,             // TFS: attribute loop (opaque emitted after OTBM_ATTR_ITEM)
  SinglePassStrict, // Canary: at most 1 TILE_FLAGS + 1 inline ITEM, zero opaque
};

enum class PodiumWireEncoding : uint8_t {
  None,                  // TFS < 10.97 or Canary with use_attribute_map == false
  OtbmAttr40,            // TFS >= 10.97 (15 B attr 40)
  CanaryAttributeMap128, // Canary with use_attribute_map == true
};

enum class ItemAttrMask : uint32_t {
  None = 0,
  ActionId = 1u << 0,          // 4
  UniqueId = 1u << 1,          // 5
  Text = 1u << 2,              // 6
  Desc = 1u << 3,              // 7
  TeleportDest = 1u << 4,      // 8
  DepotId = 1u << 5,           // 10
  RuneCharges = 1u << 6,       // 12
  HouseDoorId = 1u << 7,       // 14
  Count = 1u << 8,             // 15
  Duration = 1u << 9,          // 16
  RuntimeState17_21 = 1u << 10,// 17..21 (DecayingState..SleepStart)
  Charges = 1u << 11,          // 22 (u16)
  PodiumOutfit = 1u << 12,     // 40 (15 B)
  Tier = 1u << 13,             // 41 (1 B)
  AttributeMap = 1u << 14,     // 128 (Key-Value map)
  OpaqueUnknown = 1u << 15,    // Re-emit unknown item attribute bytes
  kCore = ActionId | UniqueId | Text | TeleportDest | DepotId | HouseDoorId |
          Count | Charges,
};

template <> struct EnableBitmaskOperators<ItemAttrMask> : std::true_type {};

enum class CustomAttrWireFormat : uint8_t { U8, U16, U32, StringU16 };

struct CustomItemAttrRule {
  uint8_t wire_id = 0;
  CustomAttrWireFormat format = CustomAttrWireFormat::U16;
  std::string_view generic_key; // Empty => opaque_attributes; non-empty => generic_attributes
};

enum class HouseTilePolicy : uint8_t {
  None = 0,
  DisallowZeroTileHouses = 1u << 0,
  DropMovables = 1u << 1,
  DropBedsAndTrashHolders = 1u << 2,
  DropFlagOnlyTiles = 1u << 3,
};

template <> struct EnableBitmaskOperators<HouseTilePolicy> : std::true_type {};

enum class StackOrderQuirks : uint8_t {
  None = 0,
  LifoEqualTopOrderHint = 1u << 0,
  LastGroundWinsAlways = 1u << 1,
  ClampEmptySplashToWater = 1u << 2,
  LastDuplicateTileWins = 1u << 3,
  ReserveLocalPlayerSlot = 1u << 4,
};

template <> struct EnableBitmaskOperators<StackOrderQuirks> : std::true_type {};

struct RenderParityFlags {
  FluidMapping fluid_mapping = FluidMapping::Tfs;
  uint8_t default_podium_direction = 0; // 2 (South) for Canary
  uint8_t max_tile_visible_things = 10;
  StackOrderQuirks stack_quirks = StackOrderQuirks::None;
  bool disallow_deprecated_items = false;
  bool skip_zero_client_id = false;
  bool remap_tantugly_podium_ex = false;

  bool operator==(const RenderParityFlags &) const noexcept = default;
};

struct EffectiveFormatRules {
  ServerFamily server_family = ServerFamily::Tfs;
  ItemDefPrecedence item_def_precedence = ItemDefPrecedence::TfsOtb;
  FluidMapping fluid_mapping = FluidMapping::Tfs;

  // OTBM container & header rules
  uint16_t supported_otbm_versions_mask = 0;
  OtbmVersion default_otbm_version = OtbmVersion::V3;
  uint32_t min_items_major = 3;
  uint32_t min_items_minor = 8;
  uint32_t default_items_major = 3;
  uint32_t default_items_minor = 57;
  bool warn_items_major_below_3 = false;
  bool require_non_empty_map_data = true;
  bool require_waypoints_node_on_v3_plus = true;
  bool warns_on_gzip_compression = true;
  bool supports_v1_inline_count = false;
  bool supports_charges_u16 = true;
  uint32_t max_string_bytes = 65535;
  bool warns_on_non_utf8_0xfd = false;

  // Item attributes & podium encoding
  ItemAttrMask allowed_item_attrs = ItemAttrMask::kCore | ItemAttrMask::Desc;
  PodiumWireEncoding podium_encoding = PodiumWireEncoding::None;
  bool encode_desc_in_attribute_map = false;
  bool encode_tier_in_attribute_map = false;
  bool supports_classification_tiers = false;
  bool podium_supports_look_type_ex = false;
  bool remap_tantugly_podium_ex = false;
  uint8_t default_podium_direction = 0;
  std::span<const CustomItemAttrRule> custom_native_attrs{};

  // Tiles, flags, zones, spawns, houses
  TileAttrParserMode tile_attr_mode = TileAttrParserMode::Loop;
  uint32_t supported_tile_flags_mask = 0x001Fu;
  bool mutually_exclusive_pvp_flags = true;
  uint8_t max_tile_visible_things = 10;

  bool allow_ext_spawn_npc_23 = false;
  int32_t min_spawn_time_sec = 10;
  uint8_t default_spawn_direction = 0;
  bool disallow_duplicate_monster_per_tile = false;

  bool allow_ext_zone_file_24 = false;
  bool allow_canary_tile_zone_19 = false;
  bool allow_tfs_zone_flag_0x0040 = false;
  bool rejects_default_zone_name = false;
  bool case_sensitive_zone_names = true;

  HouseTilePolicy house_policy =
      HouseTilePolicy::DisallowZeroTileHouses | HouseTilePolicy::DropMovables;
  StackOrderQuirks stack_quirks = StackOrderQuirks::LastDuplicateTileWins;
  bool warns_on_deprecated_items = true;
  bool render_invalidates_deprecated_items = true;
  bool warns_on_deequip_transforms = false;
  bool hides_zero_client_id_items = false;

  [[nodiscard]] bool supportsOtbmVersion(OtbmVersion v) const noexcept;
  [[nodiscard]] bool allowsItemAttr(ItemAttrMask bit) const noexcept;
  [[nodiscard]] bool validateHeaderItems(uint32_t major, uint32_t minor,
                                         OtbmVersion v,
                                         std::string *out_reason = nullptr) const;
  [[nodiscard]] RenderParityFlags toRenderParityFlags() const noexcept;
};

// Pure structural facts extracted from an OTBM header / container for canonical
// Canary vs TFS vs SRV profile inference.
struct OtbmHeaderFacts {
  OtbmVersion otbm_version = OtbmVersion::V3;
  uint32_t items_major = 0;
  uint32_t items_minor = 0;
  bool has_parsed_header = false; // True when read from an OTBM file (treats items 0.0 as Canary)
  bool is_compressed = false;
  bool is_sec = false;
  bool saw_attribute_map_128 = false;
  bool saw_canary_tile_zones = false;
  bool saw_tfs_tile_zones = false;
  bool has_ext_spawn_npc_file = false;
  bool has_ext_zone_file = false;
  bool has_explicit_split_spawn = false;
  bool has_explicit_unified_spawn = false;
  std::optional<ItemDataSource> client_data_source;
  uint32_t client_version = 0;
};

struct MapSummaryOptions {
  uint32_t client_version_number = 0;
  std::string_view client_label;
  uint32_t items_major = 0;
  uint32_t items_minor = 0;
  std::string_view zone_display_name;
  bool include_items_version = true;
  bool include_spawns = true;
  bool include_attr_map = true;
  bool include_strict_attr_label = true;
  bool include_zones = true;
  bool include_compression = true;
  bool include_uncompressed_label = true;
};

// Pure stateless domain resolvers (3-axis model: ServerFamily x ClientVersion x MapFormatProfile)
[[nodiscard]] constexpr bool
isProtobufServerFamily(ServerFamily family) noexcept {
  return family == ServerFamily::Canary || family == ServerFamily::Crystal;
}
[[nodiscard]] constexpr bool
familyUsesClientIds(ServerFamily family) noexcept {
  return isProtobufServerFamily(family);
}
[[nodiscard]] ServerFamily inferServerFamily(ItemDataSource source) noexcept;
[[nodiscard]] FluidMapping defaultFluidForFamily(ServerFamily family) noexcept;
[[nodiscard]] MapFormatProfile
resolveDefaultProfileForFamily(ServerFamily family) noexcept;
[[nodiscard]] std::string_view serverFamilyDisplayName(ServerFamily family) noexcept;
[[nodiscard]] std::string_view fluidMappingDisplayName(FluidMapping mapping) noexcept;
[[nodiscard]] std::string_view spawnModeDisplayName(SpawnStorageMode mode) noexcept;
[[nodiscard]] std::string zoneSystemDisplayName(
    std::string_view zone_system_id,
    std::string_view custom_display_name = {});
[[nodiscard]] std::string formatClientVersionShort(uint32_t version_number);

[[nodiscard]] std::string formatMapSummaryLine(
    const MapFormatProfile &profile,
    const MapSummaryOptions &options = {});

[[nodiscard]] std::string formatMapSummaryLine(
    const MapFormatProfile &profile,
    uint32_t client_version_number,
    uint32_t items_major,
    uint32_t items_minor,
    std::string_view zone_display_name = {});

[[nodiscard]] std::string formatMapConciseSummary(
    const MapFormatProfile &profile,
    bool is_sec = false,
    std::string_view zone_display_name = {});

[[nodiscard]] MapFormatProfile
inferHeaderFormatProfile(const OtbmHeaderFacts &facts) noexcept;

[[nodiscard]] MapFormatProfile
resolveDefaultMapFormatProfile(const ClientVersion &client) noexcept;
[[nodiscard]] MapFormatProfile
resolveDefaultMapFormatProfile(const ClientTemplate &tpl) noexcept;

[[nodiscard]] EffectiveFormatRules resolveFormatRules(
    const MapFormatProfile &map_profile,
    const ClientVersion *client = nullptr,
    uint32_t map_items_major = 0,
    uint32_t map_items_minor = 0) noexcept;

} // namespace MapEditor::Domain
