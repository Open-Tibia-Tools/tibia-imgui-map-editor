#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/MapFormatProfile.h"
#include <cstdint>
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

[[nodiscard]] constexpr ItemAttrMask operator|(ItemAttrMask a,
                                               ItemAttrMask b) noexcept {
  return static_cast<ItemAttrMask>(static_cast<uint32_t>(a) |
                                   static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr ItemAttrMask operator&(ItemAttrMask a,
                                               ItemAttrMask b) noexcept {
  return static_cast<ItemAttrMask>(static_cast<uint32_t>(a) &
                                   static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr ItemAttrMask operator~(ItemAttrMask a) noexcept {
  return static_cast<ItemAttrMask>(~static_cast<uint32_t>(a));
}

constexpr ItemAttrMask &operator|=(ItemAttrMask &a, ItemAttrMask b) noexcept {
  a = a | b;
  return a;
}

constexpr ItemAttrMask &operator&=(ItemAttrMask &a, ItemAttrMask b) noexcept {
  a = a & b;
  return a;
}

[[nodiscard]] constexpr bool hasFlag(ItemAttrMask mask,
                                     ItemAttrMask bit) noexcept {
  return (static_cast<uint32_t>(mask) & static_cast<uint32_t>(bit)) != 0u;
}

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

[[nodiscard]] constexpr HouseTilePolicy operator|(HouseTilePolicy a,
                                                  HouseTilePolicy b) noexcept {
  return static_cast<HouseTilePolicy>(static_cast<uint8_t>(a) |
                                      static_cast<uint8_t>(b));
}

[[nodiscard]] constexpr HouseTilePolicy operator&(HouseTilePolicy a,
                                                  HouseTilePolicy b) noexcept {
  return static_cast<HouseTilePolicy>(static_cast<uint8_t>(a) &
                                      static_cast<uint8_t>(b));
}

[[nodiscard]] constexpr HouseTilePolicy operator~(HouseTilePolicy a) noexcept {
  return static_cast<HouseTilePolicy>(~static_cast<uint8_t>(a));
}

constexpr HouseTilePolicy &operator|=(HouseTilePolicy &a,
                                      HouseTilePolicy b) noexcept {
  a = a | b;
  return a;
}

constexpr HouseTilePolicy &operator&=(HouseTilePolicy &a,
                                      HouseTilePolicy b) noexcept {
  a = a & b;
  return a;
}

[[nodiscard]] constexpr bool hasFlag(HouseTilePolicy mask,
                                     HouseTilePolicy bit) noexcept {
  return (static_cast<uint8_t>(mask) & static_cast<uint8_t>(bit)) != 0u;
}

enum class StackOrderQuirks : uint8_t {
  None = 0,
  LifoEqualTopOrderHint = 1u << 0,
  LastGroundWinsAlways = 1u << 1,
  ClampEmptySplashToWater = 1u << 2,
  LastDuplicateTileWins = 1u << 3,
  ReserveLocalPlayerSlot = 1u << 4,
};

[[nodiscard]] constexpr StackOrderQuirks operator|(StackOrderQuirks a,
                                                   StackOrderQuirks b) noexcept {
  return static_cast<StackOrderQuirks>(static_cast<uint8_t>(a) |
                                       static_cast<uint8_t>(b));
}

[[nodiscard]] constexpr StackOrderQuirks operator&(StackOrderQuirks a,
                                                   StackOrderQuirks b) noexcept {
  return static_cast<StackOrderQuirks>(static_cast<uint8_t>(a) &
                                       static_cast<uint8_t>(b));
}

[[nodiscard]] constexpr StackOrderQuirks operator~(StackOrderQuirks a) noexcept {
  return static_cast<StackOrderQuirks>(~static_cast<uint8_t>(a));
}

constexpr StackOrderQuirks &operator|=(StackOrderQuirks &a,
                                       StackOrderQuirks b) noexcept {
  a = a | b;
  return a;
}

constexpr StackOrderQuirks &operator&=(StackOrderQuirks &a,
                                       StackOrderQuirks b) noexcept {
  a = a & b;
  return a;
}

[[nodiscard]] constexpr bool hasFlag(StackOrderQuirks mask,
                                     StackOrderQuirks bit) noexcept {
  return (static_cast<uint8_t>(mask) & static_cast<uint8_t>(bit)) != 0u;
}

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
  bool supports_gzip_warning_on_tfs = true;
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
  bool warns_on_deequip_transforms = false;
  bool hides_zero_client_id_items = false;

  [[nodiscard]] bool supportsOtbmVersion(OtbmVersion v) const noexcept;
  [[nodiscard]] bool allowsItemAttr(ItemAttrMask bit) const noexcept;
  [[nodiscard]] bool validateHeaderItems(uint32_t major, uint32_t minor,
                                         OtbmVersion v,
                                         std::string *out_reason = nullptr) const;
  [[nodiscard]] RenderParityFlags toRenderParityFlags() const noexcept;
};

// Pure stateless domain resolvers (3-axis model: ServerFamily x ClientVersion x MapFormatProfile)
[[nodiscard]] ServerFamily inferServerFamily(ItemDataSource source) noexcept;
[[nodiscard]] std::string_view serverFamilyDisplayName(ServerFamily family) noexcept;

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
