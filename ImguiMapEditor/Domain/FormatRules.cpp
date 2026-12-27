#include "Domain/FormatRules.h"
#include <algorithm>
#include <format>

namespace MapEditor::Domain {
namespace {

[[nodiscard]] MapFormatProfile
buildDefaultProfile(ItemDataSource source,
                    std::span<const uint32_t> supported_versions) noexcept {
  const ServerFamily family = inferServerFamily(source);
  MapFormatProfile profile = resolveDefaultProfileForFamily(family);
  profile.source = FormatDetectionSource::InferredFromClient;

  if (isProtobufServerFamily(family)) {
    const bool has_v5 =
        std::find(supported_versions.begin(), supported_versions.end(),
                  toRawOtbmVersion(OtbmVersion::V5)) !=
        supported_versions.end();
    if (has_v5) {
      profile.otbm_version = OtbmVersion::V5;
    } else if (!supported_versions.empty()) {
      profile.otbm_version = otbmVersionFromRaw(supported_versions.front());
    } else {
      profile.otbm_version = OtbmVersion::V5;
    }
    return profile;
  }

  profile.otbm_version = !supported_versions.empty()
                             ? otbmVersionFromRaw(supported_versions.front())
                             : OtbmVersion::V3;
  return profile;
}

void clampDefaultItemsToMinimum(EffectiveFormatRules &rules) noexcept {
  if (rules.default_items_major < rules.min_items_major) {
    rules.default_items_major = rules.min_items_major;
    rules.default_items_minor = rules.min_items_minor;
  } else if (rules.default_items_major == rules.min_items_major &&
             rules.default_items_minor < rules.min_items_minor) {
    rules.default_items_minor = rules.min_items_minor;
  }
}

void populateTfsRules(EffectiveFormatRules &rules,
                      const MapFormatProfile &map_profile,
                      const ClientVersion *client,
                      uint32_t map_items_major,
                      uint32_t map_items_minor) noexcept {
  rules.server_family = ServerFamily::Tfs;
  rules.item_def_precedence =
      (client && client->getDataSource() == ItemDataSource::DAT)
          ? ItemDefPrecedence::DatOnly
          : ItemDefPrecedence::TfsOtb;
  rules.fluid_mapping = map_profile.fluid_mapping;

  const uint32_t client_ver = client ? client->getVersion() : 0u;
  const bool is_pre_800 = (client_ver > 0u && client_ver < 800u);
  const bool is_pre_810 = (client_ver > 0u && client_ver < 810u);
  const bool is_modern_1097_plus =
      (client_ver >= 1097u) ||
      (client_ver == 0u &&
       (map_items_major > 3u ||
        (map_items_major == 3u && map_items_minor >= 57u)));

  rules.supported_otbm_versions_mask =
      otbmVersionBit(OtbmVersion::V2) | otbmVersionBit(OtbmVersion::V3);
  rules.default_otbm_version = OtbmVersion::V3;

  rules.min_items_major = is_pre_810 ? 2u : 3u;
  rules.min_items_minor = is_pre_810 ? 3u : 8u;
  rules.default_items_major = (client && client->getOtbMajor() > 0u)
                                  ? client->getOtbMajor()
                                  : (is_pre_810 ? 2u : 3u);
  rules.default_items_minor = (client && client->getOtbVersion() > 0u)
                                  ? client->getOtbVersion()
                                  : (is_pre_810 ? 7u : 57u);
  clampDefaultItemsToMinimum(rules);
  rules.warn_items_major_below_3 = false;
  rules.require_non_empty_map_data = true;
  rules.require_waypoints_node_on_v3_plus = true;
  rules.warns_on_gzip_compression = true;
  rules.supports_v1_inline_count = false;
  rules.supports_charges_u16 = !is_pre_800;
  rules.max_string_bytes = 65535u;
  rules.warns_on_non_utf8_0xfd = false;

  ItemAttrMask attrs =
      ItemAttrMask::ActionId | ItemAttrMask::UniqueId | ItemAttrMask::Text |
      ItemAttrMask::Desc | ItemAttrMask::TeleportDest | ItemAttrMask::DepotId |
      ItemAttrMask::RuneCharges | ItemAttrMask::HouseDoorId |
      ItemAttrMask::Count | ItemAttrMask::Duration |
      ItemAttrMask::RuntimeState17_21 | ItemAttrMask::OpaqueUnknown;
  if (rules.supports_charges_u16) {
    attrs |= ItemAttrMask::Charges;
  }
  if (is_modern_1097_plus) {
    attrs |= ItemAttrMask::PodiumOutfit | ItemAttrMask::Tier;
  }
  rules.allowed_item_attrs = attrs;
  rules.podium_encoding = is_modern_1097_plus ? PodiumWireEncoding::OtbmAttr40
                                              : PodiumWireEncoding::None;
  rules.encode_desc_in_attribute_map = false;
  rules.encode_tier_in_attribute_map = false;

  const uint32_t eff_major =
      map_items_major > 0u ? map_items_major : rules.default_items_major;
  const uint32_t eff_minor = (map_items_major > 0u || map_items_minor > 0u)
                                 ? map_items_minor
                                 : rules.default_items_minor;
  rules.supports_classification_tiers =
      is_modern_1097_plus &&
      (eff_major > 3u || (eff_major == 3u && eff_minor >= 60u));
  rules.podium_supports_look_type_ex = false;
  rules.remap_tantugly_podium_ex = false;
  rules.default_podium_direction = 0u; // North

  rules.tile_attr_mode = TileAttrParserMode::Loop;
  rules.supported_tile_flags_mask = 0x001Fu;
  rules.mutually_exclusive_pvp_flags = true;
  rules.max_tile_visible_things = 10u;

  rules.allow_ext_spawn_npc_23 = false;
  rules.min_spawn_time_sec = 10;
  rules.default_spawn_direction = 0u;
  rules.disallow_duplicate_monster_per_tile = false;

  rules.allow_ext_zone_file_24 = false;
  rules.allow_canary_tile_zone_19 = false;
  rules.allow_tfs_zone_flag_0x0040 = true;
  rules.rejects_default_zone_name = false;
  rules.case_sensitive_zone_names = true;

  rules.house_policy =
      HouseTilePolicy::DisallowZeroTileHouses | HouseTilePolicy::DropMovables;
  rules.stack_quirks = StackOrderQuirks::LastDuplicateTileWins;
  rules.warns_on_deprecated_items = true;
  rules.render_invalidates_deprecated_items = true;
  rules.warns_on_deequip_transforms = is_modern_1097_plus;
  rules.hides_zero_client_id_items = false;
}

void populateProtobufFamilyRules(EffectiveFormatRules &rules,
                                 const MapFormatProfile &map_profile) noexcept {
  rules.server_family = map_profile.server_family;
  rules.item_def_precedence = ItemDefPrecedence::CanaryProtobuf;
  rules.fluid_mapping = map_profile.fluid_mapping;

  const bool use_attr_map = map_profile.use_attribute_map;

  uint16_t ver_mask = otbmVersionBit(OtbmVersion::V2) |
                      otbmVersionBit(OtbmVersion::V3) |
                      otbmVersionBit(OtbmVersion::V4) |
                      otbmVersionBit(OtbmVersion::V5);
  if (use_attr_map) {
    ver_mask |= otbmVersionBit(OtbmVersion::V6);
  }
  rules.supported_otbm_versions_mask = ver_mask;
  rules.default_otbm_version = OtbmVersion::V5;

  rules.min_items_major = 3u;
  rules.min_items_minor = 0u;
  rules.default_items_major = 4u;
  rules.default_items_minor = 4u;
  rules.warn_items_major_below_3 = true;
  rules.require_non_empty_map_data = true;
  rules.require_waypoints_node_on_v3_plus = true;
  rules.warns_on_gzip_compression = false;
  rules.supports_v1_inline_count = false;
  rules.supports_charges_u16 = true;
  rules.max_string_bytes = 8192u;
  rules.warns_on_non_utf8_0xfd = true;

  if (use_attr_map) {
    // Full Canary: native {4,5,6,8,10,14,15,22} + AttributeMap (128)
    rules.allowed_item_attrs =
        ItemAttrMask::kCore | ItemAttrMask::AttributeMap;
    rules.podium_encoding = PodiumWireEncoding::CanaryAttributeMap128;
  } else {
    // Strict 9-attribute Canary/Crystal mode: {4,5,6,7,8,10,14,15,22}
    rules.allowed_item_attrs = ItemAttrMask::kCore | ItemAttrMask::Desc;
    rules.podium_encoding = PodiumWireEncoding::None;
  }
  rules.encode_desc_in_attribute_map = use_attr_map;
  rules.encode_tier_in_attribute_map = use_attr_map;
  rules.supports_classification_tiers = use_attr_map;
  rules.podium_supports_look_type_ex = use_attr_map;
  rules.remap_tantugly_podium_ex = use_attr_map;
  rules.default_podium_direction = 2u; // South

  rules.tile_attr_mode = TileAttrParserMode::SinglePassStrict;
  rules.supported_tile_flags_mask = 0x001Fu;
  rules.mutually_exclusive_pvp_flags = true;
  rules.max_tile_visible_things = 10u;

  rules.allow_ext_spawn_npc_23 = true;
  rules.min_spawn_time_sec = 1;
  rules.default_spawn_direction = 0u;
  rules.disallow_duplicate_monster_per_tile = true;

  rules.allow_ext_zone_file_24 = true;
  rules.allow_canary_tile_zone_19 = true;
  rules.allow_tfs_zone_flag_0x0040 = false;
  rules.rejects_default_zone_name = true;
  rules.case_sensitive_zone_names = true;

  rules.house_policy = HouseTilePolicy::DisallowZeroTileHouses |
                       HouseTilePolicy::DropMovables |
                       HouseTilePolicy::DropBedsAndTrashHolders |
                       HouseTilePolicy::DropFlagOnlyTiles;
  rules.stack_quirks = StackOrderQuirks::LastGroundWinsAlways |
                       StackOrderQuirks::LastDuplicateTileWins |
                       StackOrderQuirks::ReserveLocalPlayerSlot;
  if (!use_attr_map) {
    rules.stack_quirks |= StackOrderQuirks::ClampEmptySplashToWater;
  }
  rules.warns_on_deprecated_items = false;
  rules.render_invalidates_deprecated_items = false;
  rules.warns_on_deequip_transforms = true;
  rules.hides_zero_client_id_items = !use_attr_map;
}

void populateSrvRules(EffectiveFormatRules &rules,
                      const MapFormatProfile &map_profile,
                      const ClientVersion *client) noexcept {
  rules.server_family = ServerFamily::Srv;
  rules.item_def_precedence = ItemDefPrecedence::Srv;
  rules.fluid_mapping = map_profile.fluid_mapping;

  rules.supported_otbm_versions_mask = otbmVersionBit(OtbmVersion::V1) |
                                       otbmVersionBit(OtbmVersion::V2) |
                                       otbmVersionBit(OtbmVersion::V3);
  rules.default_otbm_version = OtbmVersion::V3;

  rules.min_items_major = 1u;
  rules.min_items_minor = 1u;
  rules.default_items_major =
      (client && client->getOtbMajor() > 0u) ? client->getOtbMajor() : 1u;
  rules.default_items_minor =
      (client && client->getOtbVersion() > 0u) ? client->getOtbVersion() : 3u;
  clampDefaultItemsToMinimum(rules);
  rules.warn_items_major_below_3 = false;
  rules.require_non_empty_map_data = true;
  rules.require_waypoints_node_on_v3_plus = true;
  rules.warns_on_gzip_compression = true;
  rules.supports_v1_inline_count = true;
  rules.supports_charges_u16 = false;
  rules.max_string_bytes = 65535u;
  rules.warns_on_non_utf8_0xfd = false;

  rules.allowed_item_attrs =
      ItemAttrMask::ActionId | ItemAttrMask::UniqueId | ItemAttrMask::Text |
      ItemAttrMask::Desc | ItemAttrMask::TeleportDest | ItemAttrMask::DepotId |
      ItemAttrMask::RuneCharges | ItemAttrMask::HouseDoorId |
      ItemAttrMask::Count | ItemAttrMask::Duration |
      ItemAttrMask::RuntimeState17_21 | ItemAttrMask::OpaqueUnknown;
  rules.podium_encoding = PodiumWireEncoding::None;
  rules.encode_desc_in_attribute_map = false;
  rules.encode_tier_in_attribute_map = false;
  rules.supports_classification_tiers = false;
  rules.podium_supports_look_type_ex = false;
  rules.remap_tantugly_podium_ex = false;
  rules.default_podium_direction = 0u;

  rules.tile_attr_mode = TileAttrParserMode::Loop;
  rules.supported_tile_flags_mask = 0x001Fu;
  rules.mutually_exclusive_pvp_flags = true;
  rules.max_tile_visible_things = 10u;

  rules.allow_ext_spawn_npc_23 = false;
  rules.min_spawn_time_sec = 10;
  rules.default_spawn_direction = 0u;
  rules.disallow_duplicate_monster_per_tile = false;

  rules.allow_ext_zone_file_24 = false;
  rules.allow_canary_tile_zone_19 = false;
  rules.allow_tfs_zone_flag_0x0040 = false;
  rules.rejects_default_zone_name = false;
  rules.case_sensitive_zone_names = true;

  rules.house_policy =
      HouseTilePolicy::DisallowZeroTileHouses | HouseTilePolicy::DropMovables;
  rules.stack_quirks = StackOrderQuirks::LastDuplicateTileWins;
  rules.warns_on_deprecated_items = true;
  rules.render_invalidates_deprecated_items = true;
  rules.warns_on_deequip_transforms = false;
  rules.hides_zero_client_id_items = false;
}

} // namespace

bool EffectiveFormatRules::supportsOtbmVersion(OtbmVersion v) const noexcept {
  return (supported_otbm_versions_mask & otbmVersionBit(v)) != 0u;
}

bool EffectiveFormatRules::allowsItemAttr(ItemAttrMask bit) const noexcept {
  return hasFlag(allowed_item_attrs, bit);
}

bool EffectiveFormatRules::validateHeaderItems(
    uint32_t major, uint32_t minor, OtbmVersion v,
    std::string *out_reason) const {
  if (!supportsOtbmVersion(v)) {
    if (out_reason) {
      *out_reason = std::format(
          "OTBM v{} is not supported by {} server family",
          toDisplayOtbmVersion(v), serverFamilyDisplayName(server_family));
    }
    return false;
  }

  if (major < min_items_major ||
      (major == min_items_major && minor < min_items_minor)) {
    if (out_reason) {
      *out_reason = std::format(
          "{} requires items version >= {}.{} (got {}.{})",
          serverFamilyDisplayName(server_family), min_items_major,
          min_items_minor, major, minor);
    }
    return false;
  }

  return true;
}

RenderParityFlags EffectiveFormatRules::toRenderParityFlags() const noexcept {
  return RenderParityFlags{
      .fluid_mapping = fluid_mapping,
      .default_podium_direction = default_podium_direction,
      .max_tile_visible_things = max_tile_visible_things,
      .stack_quirks = stack_quirks,
      .disallow_deprecated_items = render_invalidates_deprecated_items,
      .skip_zero_client_id = hides_zero_client_id_items,
      .remap_tantugly_podium_ex = remap_tantugly_podium_ex,
  };
}

ServerFamily inferServerFamily(ItemDataSource source) noexcept {
  switch (source) {
  case ItemDataSource::Protobuf:
    return ServerFamily::Canary;
  case ItemDataSource::SRV:
    return ServerFamily::Srv;
  case ItemDataSource::OTB:
  case ItemDataSource::DAT:
    return ServerFamily::Tfs;
  }
  return ServerFamily::Tfs;
}

FluidMapping defaultFluidForFamily(ServerFamily family) noexcept {
  switch (family) {
  case ServerFamily::Canary:
  case ServerFamily::Crystal:
    return FluidMapping::Canary;
  case ServerFamily::Srv:
    return FluidMapping::Srv;
  case ServerFamily::Tfs:
    return FluidMapping::Tfs;
  }
  return FluidMapping::Tfs;
}

MapFormatProfile
resolveDefaultProfileForFamily(ServerFamily family) noexcept {
  MapFormatProfile profile{};
  profile.server_family = family;
  profile.source = FormatDetectionSource::InferredFromClient;
  profile.container_format = MapContainerFormat::Otbm;
  profile.fluid_mapping = defaultFluidForFamily(family);

  switch (family) {
  case ServerFamily::Canary:
    profile.otbm_version = OtbmVersion::V5;
    profile.compress_gzip = false;
    profile.use_attribute_map = true;
    profile.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
    profile.spawn_codec_id = std::string(SpawnCodecs::kCanarySplit);
    profile.zone_system_id = std::string(ZoneSystems::kCanary);
    break;
  case ServerFamily::Crystal:
    profile.otbm_version = OtbmVersion::V5;
    profile.compress_gzip = true;
    profile.use_attribute_map = false;
    profile.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
    profile.spawn_codec_id = std::string(SpawnCodecs::kCanarySplit);
    profile.zone_system_id = std::string(ZoneSystems::kCanary);
    break;
  case ServerFamily::Srv:
  case ServerFamily::Tfs:
    profile.otbm_version = OtbmVersion::V3;
    profile.compress_gzip = false;
    profile.use_attribute_map = false;
    profile.spawn_mode = SpawnStorageMode::Unified;
    profile.spawn_codec_id = std::string(SpawnCodecs::kTfsUnified);
    profile.zone_system_id.clear();
    break;
  }
  return profile;
}

std::string_view serverFamilyDisplayName(ServerFamily family) noexcept {
  switch (family) {
  case ServerFamily::Tfs:
    return "TFS";
  case ServerFamily::Canary:
    return "Canary";
  case ServerFamily::Crystal:
    return "Crystal";
  case ServerFamily::Srv:
    return "SRV";
  }
  return "TFS";
}

std::string_view fluidMappingDisplayName(FluidMapping mapping) noexcept {
  switch (mapping) {
  case FluidMapping::Tfs:
    return "TFS";
  case FluidMapping::Canary:
    return "Canary";
  case FluidMapping::Srv:
    return "SRV";
  }
  return "TFS";
}

std::string_view spawnModeDisplayName(SpawnStorageMode mode) noexcept {
  return (mode == SpawnStorageMode::SplitMonsterNpc)
             ? "Split (-monster.xml / -npc.xml)"
             : "Unified (-spawn.xml)";
}

std::string zoneSystemDisplayName(std::string_view zone_system_id,
                                  std::string_view custom_display_name) {
  if (zone_system_id.empty()) {
    return "No Zones";
  }
  if (!custom_display_name.empty()) {
    return std::string(custom_display_name);
  }
  if (zone_system_id == ZoneSystems::kCanary) {
    return "Canary Zones";
  }
  if (zone_system_id == ZoneSystems::kTfs) {
    return "TFS Zones";
  }
  return std::string(zone_system_id);
}

std::string formatClientVersionShort(uint32_t version_number) {
  if (version_number == 0u) {
    return {};
  }
  return version_number >= 100u
             ? std::format("{}.{:02}", version_number / 100u,
                           version_number % 100u)
             : std::to_string(version_number);
}

std::string formatMapSummaryLine(const MapFormatProfile &profile,
                                 const MapSummaryOptions &options) {
  const std::string_view family =
      serverFamilyDisplayName(profile.server_family);
  std::string out;
  out.reserve(112);

  if (!options.client_label.empty()) {
    out += std::format("{} ({})", family, options.client_label);
  } else if (options.client_version_number > 0u) {
    out += std::format("{} ({})", family,
                       formatClientVersionShort(options.client_version_number));
  } else {
    out += family;
  }

  const bool is_sec = (profile.container_format == MapContainerFormat::Sec);
  if (is_sec) {
    out += " | SEC";
  } else {
    out += std::format(" | OTBM v{}",
                       toDisplayOtbmVersion(profile.otbm_version));
    if (options.include_items_version) {
      out += std::format(" | Items {}.{}", options.items_major,
                         options.items_minor);
    }
  }

  if (options.include_spawns) {
    out += profile.usesSplitSpawns() ? " | Split Spawns" : " | Unified Spawns";
  }

  if (options.include_zones) {
    out += " | ";
    out += zoneSystemDisplayName(profile.zone_system_id,
                                 options.zone_display_name);
  }

  if (!is_sec && options.include_attr_map &&
      isProtobufServerFamily(profile.server_family)) {
    if (profile.use_attribute_map) {
      out += " | AttrMap 128";
    } else if (options.include_strict_attr_label) {
      out += " | Strict 9-Attr";
    }
  }

  if (!is_sec && options.include_compression) {
    if (profile.compress_gzip) {
      out += " | GZIP";
    } else if (options.include_uncompressed_label) {
      out += " | Uncompressed";
    }
  }

  return out;
}

std::string formatMapSummaryLine(const MapFormatProfile &profile,
                                 uint32_t client_version_number,
                                 uint32_t items_major,
                                 uint32_t items_minor,
                                 std::string_view zone_display_name) {
  return formatMapSummaryLine(
      profile,
      MapSummaryOptions{
          .client_version_number = client_version_number,
          .items_major = items_major,
          .items_minor = items_minor,
          .zone_display_name = zone_display_name,
      });
}

std::string formatMapConciseSummary(const MapFormatProfile &profile,
                                    bool is_sec,
                                    std::string_view zone_display_name) {
  const std::string_view family =
      serverFamilyDisplayName(profile.server_family);
  if (is_sec || profile.container_format == MapContainerFormat::Sec) {
    return std::format("{} | SEC", family);
  }
  std::string out = std::format(
      "{} | OTBM v{}", family, toDisplayOtbmVersion(profile.otbm_version));
  if (profile.compress_gzip) {
    out += " | GZIP";
  }
  out += profile.usesSplitSpawns() ? " | Split Spawns" : " | Unified Spawns";
  if (!profile.zone_system_id.empty()) {
    out += " | ";
    out += zoneSystemDisplayName(profile.zone_system_id, zone_display_name);
  }
  return out;
}

MapFormatProfile
inferHeaderFormatProfile(const OtbmHeaderFacts &facts) noexcept {
  MapFormatProfile profile;
  if (facts.is_sec) {
    profile.container_format = MapContainerFormat::Sec;
    profile.server_family = ServerFamily::Srv;
    profile.source = FormatDetectionSource::DetectedFromFile;
    profile.otbm_version = facts.otbm_version;
    profile.compress_gzip = false;
    profile.use_attribute_map = false;
    profile.spawn_mode = SpawnStorageMode::Unified;
    profile.spawn_codec_id = std::string(SpawnCodecs::kTfsUnified);
    profile.fluid_mapping = FluidMapping::Srv;
    return profile;
  }

  profile.container_format = MapContainerFormat::Otbm;
  profile.otbm_version = facts.otbm_version;
  profile.compress_gzip = facts.is_compressed;

  const bool is_v5 = (facts.otbm_version == OtbmVersion::V5);
  const bool is_v6 = (facts.otbm_version == OtbmVersion::V6);
  const bool items_canary_4 = (facts.items_major >= 4u);
  const bool items_canary_0 =
      (facts.items_major == 0u && facts.items_minor == 0u) &&
      (facts.has_parsed_header || facts.client_version >= 1200u);

  const bool hard_protobuf_wire =
      facts.is_compressed || is_v6 || facts.saw_attribute_map_128 ||
      facts.saw_canary_tile_zones || facts.has_ext_spawn_npc_file ||
      facts.has_ext_zone_file || facts.has_explicit_split_spawn;
  const bool soft_protobuf_header = is_v5 || items_canary_4 || items_canary_0;
  const ServerFamily proto_family =
      (facts.is_compressed && !facts.saw_attribute_map_128 && !is_v6)
          ? ServerFamily::Crystal
          : ServerFamily::Canary;
  const bool proto_attr_map =
      is_v6 || facts.saw_attribute_map_128 || !facts.is_compressed;

  if (hard_protobuf_wire) {
    profile.server_family = proto_family;
    profile.source = FormatDetectionSource::DetectedFromFile;
    profile.use_attribute_map = proto_attr_map;
  } else if (facts.saw_tfs_tile_zones) {
    profile.server_family = ServerFamily::Tfs;
    profile.source = FormatDetectionSource::DetectedFromFile;
    profile.use_attribute_map = false;
  } else if (soft_protobuf_header) {
    profile.server_family = proto_family;
    profile.source = FormatDetectionSource::DetectedFromFile;
    profile.use_attribute_map = proto_attr_map;
  } else if (facts.has_explicit_unified_spawn) {
    profile.server_family = ServerFamily::Tfs;
    profile.source = FormatDetectionSource::DetectedFromFile;
    profile.use_attribute_map = false;
  } else if (facts.client_data_source.has_value()) {
    const bool is_proto_client =
        (*facts.client_data_source == ItemDataSource::Protobuf);
    profile.server_family =
        is_proto_client ? proto_family
                        : inferServerFamily(*facts.client_data_source);
    profile.source = FormatDetectionSource::InferredFromClient;
    profile.use_attribute_map = is_proto_client && proto_attr_map;
  } else {
    profile.server_family = ServerFamily::Tfs;
    profile.source = FormatDetectionSource::InferredFromClient;
    profile.use_attribute_map = false;
  }

  profile.fluid_mapping = defaultFluidForFamily(profile.server_family);

  if (facts.has_ext_spawn_npc_file || facts.has_explicit_split_spawn) {
    profile.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
    profile.spawn_codec_id = std::string(SpawnCodecs::kCanarySplit);
  } else if (facts.has_explicit_unified_spawn) {
    profile.spawn_mode = SpawnStorageMode::Unified;
    profile.spawn_codec_id = std::string(SpawnCodecs::kTfsUnified);
  } else if (isProtobufServerFamily(profile.server_family) &&
             (is_v5 || is_v6)) {
    profile.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
    profile.spawn_codec_id = std::string(SpawnCodecs::kCanarySplit);
  } else {
    profile.spawn_mode = SpawnStorageMode::Unified;
    profile.spawn_codec_id = std::string(SpawnCodecs::kTfsUnified);
  }

  if (facts.saw_canary_tile_zones || facts.has_ext_zone_file) {
    profile.zone_system_id = std::string(ZoneSystems::kCanary);
  } else if (facts.saw_tfs_tile_zones) {
    profile.zone_system_id = std::string(ZoneSystems::kTfs);
  }

  return profile;
}

MapFormatProfile
resolveDefaultMapFormatProfile(const ClientVersion &client) noexcept {
  return buildDefaultProfile(client.getDataSource(),
                             client.getMapVersionsSupported());
}

MapFormatProfile
resolveDefaultMapFormatProfile(const ClientTemplate &tpl) noexcept {
  return buildDefaultProfile(tpl.data_source, tpl.otbm_versions);
}

EffectiveFormatRules resolveFormatRules(const MapFormatProfile &map_profile,
                                        const ClientVersion *client,
                                        uint32_t map_items_major,
                                        uint32_t map_items_minor) noexcept {
  const bool client_matches_family =
      client != nullptr &&
      (inferServerFamily(client->getDataSource()) == map_profile.server_family ||
       (client->getDataSource() == ItemDataSource::Protobuf &&
        isProtobufServerFamily(map_profile.server_family)));
  const ClientVersion *matched_client = client_matches_family ? client : nullptr;

  EffectiveFormatRules rules;
  switch (map_profile.server_family) {
  case ServerFamily::Tfs:
    populateTfsRules(rules, map_profile, matched_client, map_items_major,
                     map_items_minor);
    break;
  case ServerFamily::Canary:
  case ServerFamily::Crystal:
    populateProtobufFamilyRules(rules, map_profile);
    break;
  case ServerFamily::Srv:
    populateSrvRules(rules, map_profile, matched_client);
    break;
  }
  return rules;
}

} // namespace MapEditor::Domain
