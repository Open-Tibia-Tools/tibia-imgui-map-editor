#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/History/TileSnapshot.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/ConfigService.h"
#include "Services/OtbmSettings.h"
#include "Tests/ServerFormatRulesHardeningTests.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

// Compile-time memory layout invariants (Wave 1 gate)
static_assert(sizeof(Domain::Item) <= 48,
              "Domain::Item must stay <= 48 bytes");
#if !defined(_ITERATOR_DEBUG_LEVEL) || _ITERATOR_DEBUG_LEVEL == 0
static_assert(sizeof(Domain::Tile) <= 120,
              "Domain::Tile must stay <= 120 bytes");
#endif
static_assert(sizeof(Domain::TileFlag) == sizeof(uint32_t),
              "Domain::TileFlag must be 32 bits wide");

void testOtbmVersionV6AndHelpers() {
  require(toRawOtbmVersion(OtbmVersion::V6) == 5u, "V6 raw must be 5");
  require(kOtbmVersionMax == 5u, "kOtbmVersionMax must be 5");
  require(toDisplayOtbmVersion(OtbmVersion::V1) == 1u &&
              toDisplayOtbmVersion(OtbmVersion::V6) == 6u,
          "Display OTBM version mismatch");
  require(otbmVersionBit(OtbmVersion::V1) == 1u &&
              otbmVersionBit(OtbmVersion::V6) == (1u << 5u),
          "otbmVersionBit mismatch");
  require(!otbmSupportsInlineWaypoints(OtbmVersion::V1) &&
              !otbmSupportsInlineWaypoints(OtbmVersion::V2) &&
              otbmSupportsInlineWaypoints(OtbmVersion::V3) &&
              otbmSupportsInlineWaypoints(OtbmVersion::V6),
          "otbmSupportsInlineWaypoints gate mismatch");
  require(otbmVersionFromRaw(5u) == OtbmVersion::V6 &&
              otbmVersionFromRaw(99u) == OtbmVersion::V6,
          "otbmVersionFromRaw clamping mismatch");
}

void testResolveFormatRulesMatrix() {
  require(inferServerFamily(ItemDataSource::OTB) == ServerFamily::Tfs, "OTB -> TFS");
  require(inferServerFamily(ItemDataSource::Protobuf) == ServerFamily::Canary,
          "Protobuf -> Canary");
  require(inferServerFamily(ItemDataSource::SRV) == ServerFamily::Srv, "SRV -> SRV");
  require(serverFamilyDisplayName(ServerFamily::Tfs) == "TFS" &&
              serverFamilyDisplayName(ServerFamily::Canary) == "Canary" &&
              serverFamilyDisplayName(ServerFamily::Srv) == "SRV",
          "serverFamilyDisplayName mismatch");

  // 1) TFS 7.70 (< 800): OTB v2 >= 2.3 (clamped from template otbMajor=1), no Charges (22), no V1 inline count
  {
    ClientVersion cv(1, 770, "7.70", 3);
    cv.setDataSource(ItemDataSource::OTB);
    cv.setOtbMajor(1); // Matches real clients_templates.toml 7.70 entry
    const MapFormatProfile prof = resolveDefaultMapFormatProfile(cv);
    require(prof.server_family == ServerFamily::Tfs && prof.fluid_mapping == FluidMapping::Tfs &&
                prof.spawn_codec_id == SpawnCodecs::kTfsUnified, "TFS 7.70 default profile mismatch");
    const EffectiveFormatRules r = resolveFormatRules(prof, &cv);
    require(r.min_items_major == 2u && r.min_items_minor == 3u &&
                r.default_items_major == 2u && r.default_items_minor == 3u &&
                r.validateHeaderItems(r.default_items_major, r.default_items_minor, r.default_otbm_version),
            "TFS 7.70 defaults must clamp to >= 2.3 and pass validateHeaderItems()");
    require(!r.supports_v1_inline_count && !r.supports_charges_u16 &&
                !r.allowsItemAttr(ItemAttrMask::Charges) && r.allowsItemAttr(ItemAttrMask::RuneCharges),
            "TFS < 800 must disable V1 inline count and u16 Charges (22)");
    require(!r.allowsItemAttr(ItemAttrMask::PodiumOutfit) && !r.allowsItemAttr(ItemAttrMask::Tier) &&
                r.podium_encoding == PodiumWireEncoding::None && !r.warns_on_deequip_transforms,
            "TFS 7.70 must disallow PodiumOutfit/Tier/deequip warnings");
  }

  // 2) TFS 8.00: OTB v2 >= 2.3, Charges (22) enabled, no V1 inline count, no Podium/Tier
  {
    ClientVersion cv(2, 800, "8.00", 7);
    cv.setDataSource(ItemDataSource::OTB);
    cv.setOtbMajor(2);
    MapFormatProfile v1_prof = resolveDefaultMapFormatProfile(cv);
    v1_prof.otbm_version = OtbmVersion::V1;
    const EffectiveFormatRules r = resolveFormatRules(v1_prof, &cv);
    require(r.min_items_major == 2u && r.min_items_minor == 3u &&
                !r.supports_v1_inline_count && r.supports_charges_u16 &&
                r.allowsItemAttr(ItemAttrMask::Charges),
            "TFS 8.00 OTB/V1/Charges mismatch");
    require(!r.allowsItemAttr(ItemAttrMask::PodiumOutfit) && !r.allowsItemAttr(ItemAttrMask::Tier) &&
                !r.allowsItemAttr(ItemAttrMask::AttributeMap) &&
                r.tile_attr_mode == TileAttrParserMode::Loop && r.min_spawn_time_sec == 10 &&
                r.item_def_precedence == ItemDefPrecedence::TfsOtb, "TFS 8.00 family defaults mismatch");
  }

  // 3) TFS 8.60: OTB v3 >= 3.8, Charges enabled, no Podium/Tier
  {
    ClientVersion cv(3, 860, "8.60", 20);
    cv.setDataSource(ItemDataSource::OTB);
    cv.setOtbMajor(3);
    const EffectiveFormatRules r = resolveFormatRules(resolveDefaultMapFormatProfile(cv), &cv);
    std::string reason;
    require(r.min_items_major == 3u && r.min_items_minor == 8u &&
                !r.validateHeaderItems(2u, 7u, OtbmVersion::V3, &reason) && !reason.empty() &&
                r.validateHeaderItems(3u, 20u, OtbmVersion::V3) &&
                !r.allowsItemAttr(ItemAttrMask::PodiumOutfit) && !r.allowsItemAttr(ItemAttrMask::Tier),
            "TFS 8.60 rules mismatch");
  }

  // 4) TFS 10.98 + TFS-ZONES: PodiumOutfit (40) + Tier (41) + deequip warnings
  {
    ClientVersion cv(4, 1098, "10.98", 57);
    cv.setDataSource(ItemDataSource::OTB);
    cv.setOtbMajor(3);
    MapFormatProfile prof = resolveDefaultMapFormatProfile(cv);
    prof.zone_system_id = std::string(ZoneSystems::kTfs);
    prof.otbm_version = OtbmVersion::V1; // Even with V1 profile, TFS 10.98 does not support V1 inline count
    const EffectiveFormatRules r = resolveFormatRules(prof, &cv);
    require(!r.supports_v1_inline_count &&
                r.allowsItemAttr(ItemAttrMask::PodiumOutfit) && r.allowsItemAttr(ItemAttrMask::Tier) &&
                !r.allowsItemAttr(ItemAttrMask::AttributeMap) &&
                r.podium_encoding == PodiumWireEncoding::OtbmAttr40 &&
                r.default_podium_direction == 0u && r.warns_on_deequip_transforms &&
                r.allow_tfs_zone_flag_0x0040 && !r.allow_canary_tile_zone_19 &&
                !r.allow_ext_zone_file_24 && !r.allow_ext_spawn_npc_23,
            "TFS-ZONES 10.98 rule flags mismatch");
  }

  // 5) Canary with use_attribute_map = true (Canary 15.25 mode)
  {
    ClientVersion cv(5, 1525, "15.25", 4);
    cv.setDataSource(ItemDataSource::Protobuf);
    cv.setOtbMajor(4);
    cv.setMapVersionsSupported({4u, 3u, 2u});
    const MapFormatProfile prof = resolveDefaultMapFormatProfile(cv);
    require(prof.server_family == ServerFamily::Canary && prof.otbm_version == OtbmVersion::V5 &&
                prof.use_attribute_map && !prof.compress_gzip && prof.usesSplitSpawns() &&
                prof.spawn_codec_id == SpawnCodecs::kCanarySplit &&
                prof.zone_system_id == ZoneSystems::kCanary &&
                prof.fluid_mapping == FluidMapping::Canary, "Canary default profile mismatch");

    const EffectiveFormatRules r = resolveFormatRules(prof, &cv);
    require(r.item_def_precedence == ItemDefPrecedence::CanaryProtobuf &&
                r.supportsOtbmVersion(OtbmVersion::V6) &&
                r.default_items_major == 4u && r.default_items_minor == 4u &&
                r.warn_items_major_below_3 && r.max_string_bytes == 8192u &&
                r.warns_on_non_utf8_0xfd && r.tile_attr_mode == TileAttrParserMode::SinglePassStrict &&
                r.min_spawn_time_sec == 1 && r.default_podium_direction == 2u &&
                r.podium_encoding == PodiumWireEncoding::CanaryAttributeMap128 &&
                r.podium_supports_look_type_ex && r.encode_desc_in_attribute_map &&
                r.encode_tier_in_attribute_map && r.allow_ext_spawn_npc_23 &&
                r.allow_ext_zone_file_24 && r.allow_canary_tile_zone_19 &&
                !r.allow_tfs_zone_flag_0x0040 && r.rejects_default_zone_name,
            "Canary full AttributeMap rules mismatch");
    require(r.allowsItemAttr(ItemAttrMask::AttributeMap) && !r.allowsItemAttr(ItemAttrMask::Desc) &&
                !r.allowsItemAttr(ItemAttrMask::Duration) && !r.allowsItemAttr(ItemAttrMask::PodiumOutfit) &&
                !r.allowsItemAttr(ItemAttrMask::Tier) && !r.allowsItemAttr(ItemAttrMask::OpaqueUnknown) &&
                !r.validateHeaderItems(0u, 0u, OtbmVersion::V5) &&
                r.validateHeaderItems(4u, 4u, OtbmVersion::V6),
            "Canary AttributeMap attr/header checks mismatch");
    const RenderParityFlags rf = r.toRenderParityFlags();
    require(rf.fluid_mapping == FluidMapping::Canary && rf.default_podium_direction == 2u &&
                rf.max_tile_visible_things == 10u && rf.remap_tantugly_podium_ex &&
                !rf.skip_zero_client_id &&
                hasFlag(rf.stack_quirks, StackOrderQuirks::LastGroundWinsAlways) &&
                hasFlag(rf.stack_quirks, StackOrderQuirks::ReserveLocalPlayerSlot) &&
                !hasFlag(rf.stack_quirks, StackOrderQuirks::ClampEmptySplashToWater),
            "Canary full RenderParityFlags mismatch");
  }

  // 6) Canary with use_attribute_map = false + compress_gzip = true (strict 9-attr Crystal mode)
  {
    ClientVersion cv(6, 1530, "15.30", 4);
    cv.setDataSource(ItemDataSource::Protobuf);
    cv.setOtbMajor(4);
    MapFormatProfile prof = resolveDefaultMapFormatProfile(cv);
    prof.use_attribute_map = false;
    prof.compress_gzip = true;

    const EffectiveFormatRules r = resolveFormatRules(prof, &cv);
    const ItemAttrMask expectedStrict = ItemAttrMask::kCore | ItemAttrMask::Desc;
    require(!r.supportsOtbmVersion(OtbmVersion::V6) && r.supportsOtbmVersion(OtbmVersion::V5) &&
                r.podium_encoding == PodiumWireEncoding::None && !r.encode_desc_in_attribute_map &&
                !r.podium_supports_look_type_ex && r.hides_zero_client_id_items &&
                r.allowed_item_attrs == expectedStrict && !r.allowsItemAttr(ItemAttrMask::AttributeMap) &&
                r.allowsItemAttr(ItemAttrMask::Desc) &&
                hasFlag(r.stack_quirks, StackOrderQuirks::ClampEmptySplashToWater),
            "Canary strict 9-attr mode rules mismatch");

    // ADR-05: GZIP + AttributeMap differences MUST NOT block multi-tab coexistence
    MapFormatProfile canary_uncompressed = prof;
    canary_uncompressed.use_attribute_map = true;
    canary_uncompressed.compress_gzip = false;
    require(prof.isSecondMapCompatibleWith(canary_uncompressed) &&
                canary_uncompressed.isSecondMapCompatibleWith(prof),
            "ADR-05: compress_gzip and use_attribute_map must be multi-tab compatible");
  }

  // 7) SRV family
  {
    ClientVersion cv(7, 770, "7.7-srv", 0);
    cv.setDataSource(ItemDataSource::SRV);
    const MapFormatProfile prof = resolveDefaultMapFormatProfile(cv);
    const EffectiveFormatRules r = resolveFormatRules(prof, &cv);
    require(prof.server_family == ServerFamily::Srv && prof.fluid_mapping == FluidMapping::Srv &&
                r.item_def_precedence == ItemDefPrecedence::Srv && r.supports_v1_inline_count &&
                !r.supports_charges_u16 && !r.allow_ext_spawn_npc_23 &&
                !r.allow_tfs_zone_flag_0x0040 && r.min_spawn_time_sec == 10,
            "SRV format rules mismatch");
  }
}

void testFluidMappingsDetectionAndTranslation() {
  // Exact TFS server constants (const.h)
  require(serverFluidToSpritePattern(LIQUID_NONE, FluidMapping::Tfs) == 0u, "TFS None");
  require(serverFluidToSpritePattern(LIQUID_WATER, FluidMapping::Tfs) == 1u, "TFS Water");
  require(serverFluidToSpritePattern(LIQUID_BLOOD, FluidMapping::Tfs) == 2u, "TFS Blood");
  require(serverFluidToSpritePattern(LIQUID_BEER, FluidMapping::Tfs) == 3u, "TFS Beer");
  require(serverFluidToSpritePattern(LIQUID_SLIME, FluidMapping::Tfs) == 4u, "TFS Slime");
  require(serverFluidToSpritePattern(LIQUID_LEMONADE, FluidMapping::Tfs) == 5u, "TFS Lemonade");
  require(serverFluidToSpritePattern(LIQUID_MILK, FluidMapping::Tfs) == 6u, "TFS Milk");
  require(serverFluidToSpritePattern(LIQUID_MANAFLUID, FluidMapping::Tfs) == 7u, "TFS Mana");
  require(serverFluidToSpritePattern(LIQUID_WINE, FluidMapping::Tfs) == 7u, "TFS Wine");
  require(serverFluidToSpritePattern(LIQUID_MUD, FluidMapping::Tfs) == 3u, "TFS Mud");
  require(serverFluidToSpritePattern(LIQUID_MEAD, FluidMapping::Tfs) == 3u, "TFS Mead");

  // Exact Canary / Crystal server constants (utils_definitions.hpp: 0..20, 21+ loops mod 21)
  constexpr std::array<uint8_t, 21> kExpectedCanary = {
      0, 1, 7, 3, 3, 2, 4, 3, 5, 6, 7, 2, 5, 3, 5, 6, 3, 3, 0, 2, 3};
  for (uint16_t id = 0; id < kExpectedCanary.size(); ++id) {
    require(serverFluidToSpritePattern(id, FluidMapping::Canary) == kExpectedCanary[id],
            "Canary fluid color mismatch for id=" + std::to_string(id));
  }
  require(serverFluidToSpritePattern(21u, FluidMapping::Canary) == 0u &&
              serverFluidToSpritePattern(26u, FluidMapping::Canary) == 2u,
          "Canary fluid 21+ wraparound mismatch");
  require(fluidIdToName(18u, FluidMapping::Canary) == "Ink" &&
              fluidIdToName(19u, FluidMapping::Canary) == "Candy" &&
              fluidIdToName(20u, FluidMapping::Canary) == "Chocolate",
          "Canary 18..20 fluid names mismatch");

  // Exact SRV sequential constants (0..12, >=13 -> 0)
  constexpr std::array<uint8_t, 13> kExpectedSrv = {
      0, 1, 7, 3, 3, 2, 4, 3, 5, 6, 7, 2, 5};
  for (uint16_t id = 0; id < kExpectedSrv.size(); ++id) {
    require(serverFluidToSpritePattern(id, FluidMapping::Srv) == kExpectedSrv[id],
            "SRV fluid color mismatch for id=" + std::to_string(id));
  }
  for (uint16_t id = 13; id <= 25; ++id) {
    require(serverFluidToSpritePattern(id, FluidMapping::Srv) == 0u,
            "SRV fluid >=13 must map to 0");
  }

  // Validate all three validFluidTypesForMapping tables
  for (FluidMapping m : {FluidMapping::Tfs, FluidMapping::Canary, FluidMapping::Srv}) {
    const auto span = validFluidTypesForMapping(m);
    std::unordered_set<uint16_t> seen;
    for (const auto &entry : span) {
      require(entry.id != 0u && !entry.name.empty(), "Invalid fluid table entry");
      require(seen.insert(entry.id).second, "Duplicate fluid ID in table");
      require(fluidIdToName(entry.id, m) == entry.name, "fluidIdToName mismatch");
      require(static_cast<uint8_t>(entry.color_group) ==
                  serverFluidToSpritePattern(entry.id, m),
              "FluidColorGroup must match serverFluidToSpritePattern");
    }
  }
  require(validFluidTypesForMapping(FluidMapping::Tfs).size() == 22u &&
              validFluidTypesForMapping(FluidMapping::Canary).size() == 20u &&
              validFluidTypesForMapping(FluidMapping::Srv).size() == 12u,
          "Fluid mapping table sizes mismatch");

  // Translation accuracy + color-preservation invariant across all pairs
  require(translateFluidId(LIQUID_BLOOD, FluidMapping::Tfs, FluidMapping::Canary) == 5u &&
              translateFluidId(5u, FluidMapping::Canary, FluidMapping::Tfs) == LIQUID_BLOOD &&
              translateFluidId(LIQUID_WINE, FluidMapping::Tfs, FluidMapping::Canary) == 2u &&
              translateFluidId(18u, FluidMapping::Canary, FluidMapping::Tfs) == LIQUID_INK &&
              translateFluidId(16u, FluidMapping::Canary, FluidMapping::Tfs) == LIQUID_MEAD &&
              translateFluidId(2u, FluidMapping::Srv, FluidMapping::Tfs) == LIQUID_WINE,
          "Semantic fluid translation mismatch");

  for (FluidMapping from : {FluidMapping::Tfs, FluidMapping::Canary, FluidMapping::Srv}) {
    for (FluidMapping to : {FluidMapping::Tfs, FluidMapping::Canary, FluidMapping::Srv}) {
      for (const auto &entry : validFluidTypesForMapping(from)) {
        const uint16_t translated = translateFluidId(entry.id, from, to);
        require(serverFluidToSpritePattern(translated, to) ==
                    serverFluidToSpritePattern(entry.id, from),
                "translateFluidId must preserve sprite color group");
      }
    }
  }

  // Auto-detection from items.xml id < 100 entries
  const std::array<FluidXmlEntry, 3> canaryXml = {{{1, "water"}, {2, "wine"}, {18, "ink"}}};
  const std::array<FluidXmlEntry, 3> srvXml = {{{1, "water"}, {2, "wine"}, {12, "lemonade"}}};
  const std::array<FluidXmlEntry, 2> tfsXml = {{{1, "water"}, {2, "blood"}}};
  const std::array<FluidXmlEntry, 1> tfsLifeXml = {{{2, "LIFEFLUID"}}};
  const std::array<FluidXmlEntry, 1> ambiguousXml = {{{1, "water"}}};

  require(detectFluidMapping(canaryXml) == FluidMapping::Canary,
          "detectFluidMapping must detect Canary");
  require(detectFluidMapping(srvXml) == FluidMapping::Srv,
          "detectFluidMapping must detect Srv");
  require(detectFluidMapping(tfsXml) == FluidMapping::Tfs &&
              detectFluidMapping(tfsLifeXml) == FluidMapping::Tfs,
          "detectFluidMapping must detect Tfs");
  require(!detectFluidMapping(ambiguousXml).has_value() &&
              !detectFluidMapping({}).has_value(),
          "detectFluidMapping must return nullopt on ambiguous/empty input");
}

void testTileInvariantsAndChunkCreatures() {
  // 1) Mutual exclusion in addFlag() and orMapFlags() (PZ > NoPvp > PvpZone)
  {
    Tile t(Position{10, 10, 7});
    t.addFlag(TileFlag::NoLogout);
    t.addFlag(TileFlag::NoPvp);
    require(t.hasFlag(TileFlag::NoLogout) && t.hasFlag(TileFlag::NoPvp),
            "NoLogout + NoPvp must coexist");

    t.addFlag(TileFlag::PvpZone);
    require(t.hasFlag(TileFlag::NoLogout) && t.hasFlag(TileFlag::PvpZone) &&
                !t.hasFlag(TileFlag::NoPvp),
            "addFlag(PvpZone) must clear NoPvp while preserving NoLogout");

    t.addFlag(TileFlag::ProtectionZone);
    require(t.hasFlag(TileFlag::ProtectionZone) && t.hasFlag(TileFlag::NoLogout) &&
                !t.hasFlag(TileFlag::PvpZone) && !t.hasFlag(TileFlag::NoPvp),
            "addFlag(ProtectionZone) must clear PvpZone/NoPvp");

    // Multi-bit addFlag resolves by priority PZ > NoPvp > PvpZone
    Tile multi(Position{11, 10, 7});
    multi.addFlag(TileFlag::ProtectionZone | TileFlag::NoPvp | TileFlag::PvpZone);
    require(multi.getFlags() == TileFlag::ProtectionZone,
            "Multi-bit addFlag must prioritize PZ");

    Tile nopvp_pvp(Position{12, 10, 7});
    nopvp_pvp.orMapFlags(static_cast<uint32_t>(TileFlag::NoPvp | TileFlag::PvpZone |
                                               TileFlag::NoLogout));
    require(nopvp_pvp.getFlags() == (TileFlag::NoPvp | TileFlag::NoLogout),
            "orMapFlags must prioritize NoPvp > PvpZone");

    // Priority when OR-ing lower-priority flag onto existing PZ
    Tile pz_existing(Position{13, 10, 7});
    pz_existing.orMapFlags(static_cast<uint32_t>(TileFlag::ProtectionZone));
    pz_existing.orMapFlags(static_cast<uint32_t>(TileFlag::PvpZone));
    require(pz_existing.getFlags() == TileFlag::ProtectionZone,
            "orMapFlags must preserve PZ over lower-priority PvpZone");
  }

  // 2) Tile::addBorderItem() prepends isOnTop() borders to start of OnTop bucket (P1-02)
  {
    ItemType ord1;
    ord1.server_id = 101;
    ord1.flags = ItemFlag::AlwaysOnBottom;
    ord1.always_on_top_order = 1;

    ItemType common;
    common.server_id = 200;

    ItemType onTopHigh;
    onTopHigh.server_id = 301;
    onTopHigh.flags = ItemFlag::OnTop;

    ItemType onTopLow;
    onTopLow.server_id = 302;
    onTopLow.flags = ItemFlag::OnTop;

    Tile tile(Position{20, 20, 7});
    auto i1 = std::make_unique<Item>(101);
    i1->setType(&ord1);
    auto ic = std::make_unique<Item>(200);
    ic->setType(&common);
    tile.addStackedItem(std::move(i1));
    tile.addStackedItem(std::move(ic));

    // Descending zOrder loop inserts high first, then low
    auto hi = std::make_unique<Item>(301);
    hi->setType(&onTopHigh);
    auto lo = std::make_unique<Item>(302);
    lo->setType(&onTopLow);
    tile.addBorderItem(std::move(hi));
    tile.addBorderItem(std::move(lo));

    require(tile.getItemCount() == 4u &&
                tile.getItem(0)->getServerId() == 101u &&
                tile.getItem(1)->getServerId() == 200u &&
                tile.getItem(2)->getServerId() == 302u &&
                tile.getItem(3)->getServerId() == 301u,
            "addBorderItem(isOnTop) must prepend at start of OnTop bucket ([low, high])");
  }

  // 3) Tile::insertAfterMaintainingTier() protects contiguous isOnBottom() prefix (P2-03)
  {
    ItemType wall;
    wall.server_id = 400;
    wall.flags = ItemFlag::AlwaysOnBottom;
    wall.always_on_top_order = 2;

    ItemType wallDecoBottom;
    wallDecoBottom.server_id = 401;
    wallDecoBottom.flags = ItemFlag::AlwaysOnBottom;
    wallDecoBottom.always_on_top_order = 2;

    ItemType commonDeco;
    commonDeco.server_id = 402;

    Tile tile(Position{21, 20, 7});
    auto w1 = std::make_unique<Item>(400);
    w1->setType(&wall);
    auto w2 = std::make_unique<Item>(400);
    w2->setType(&wall);
    tile.addStackedItem(std::move(w1));
    tile.addStackedItem(std::move(w2));

    // Same-bucket wall decoration inserts directly after anchor 0
    auto db = std::make_unique<Item>(401);
    db->setType(&wallDecoBottom);
    tile.insertAfterMaintainingTier(0u, std::move(db));
    require(tile.getItemCount() == 3u &&
                tile.getItem(0)->getServerId() == 400u &&
                tile.getItem(1)->getServerId() == 401u &&
                tile.getItem(2)->getServerId() == 400u,
            "Same-tier decoration must insert right after anchor");

    // Non-bottom decoration must NOT split the isOnBottom() prefix
    auto dc = std::make_unique<Item>(402);
    dc->setType(&commonDeco);
    tile.insertAfterMaintainingTier(0u, std::move(dc));
    require(tile.getItemCount() == 4u &&
                tile.getItem(0)->getServerId() == 400u &&
                tile.getItem(1)->getServerId() == 401u &&
                tile.getItem(2)->getServerId() == 400u &&
                tile.getItem(3)->getServerId() == 402u,
            "Non-bottom decoration must append past isOnBottom() prefix");
  }

  // 4) Tile::isBlocking() returns true when !hasGround() (P1-29)
  {
    ItemType walkableGround;
    walkableGround.server_id = 100;
    walkableGround.group = ItemGroup::Ground;

    ItemType blockingItem;
    blockingItem.server_id = 500;
    blockingItem.flags = ItemFlag::Unpassable;

    Tile tile(Position{22, 20, 7});
    require(tile.isBlocking(), "Groundless tile must report isBlocking() == true");
    tile.emplaceGround(100u, &walkableGround);
    require(!tile.isBlocking(), "Walkable ground tile must not block");
    auto blk = std::make_unique<Item>(500u);
    blk->setType(&blockingItem);
    tile.addStackedItem(std::move(blk));
    require(tile.isBlocking(), "Tile with unpassable item must block");
  }

  // 5) Tile::hasOtbmContent() excludes pure spawn/creature tiles (P2-08)
  {
    Tile spawnOnly(Position{23, 20, 7});
    spawnOnly.setSpawn(std::make_unique<Spawn>(Position{23, 20, 7}, 2));
    spawnOnly.setCreature(std::make_unique<Creature>("Rat", 60, 2, false));
    require(!spawnOnly.hasOtbmContent() && spawnOnly.hasSerializableContent(),
            "Pure spawn/creature tile must have hasOtbmContent()==false and hasSerializableContent()==true");

    spawnOnly.addFlag(TileFlag::ProtectionZone);
    require(spawnOnly.hasOtbmContent(),
            "Tile with flag must have hasOtbmContent()==true");
  }

  // 6) Chunk::hasCreatures() tracks creature count
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    const Position pos{5, 5, 7};
    Tile *t = map.getOrCreateTile(pos);
    const Chunk *ch = map.getChunk(0, 0, 7);
    require(ch && !ch->hasCreatures(), "Fresh chunk must have hasCreatures()==false");
    t->setCreature(std::make_unique<Creature>("Orc", 60, 2, false));
    require(ch->hasCreatures(), "Chunk with creature must have hasCreatures()==true");
    t->removeCreature();
    require(!ch->hasCreatures(), "Chunk after creature removal must have hasCreatures()==false");
  }
}

void testItemTypeParityAdditions() {
  ItemType chargesGroup;
  chargesGroup.group = ItemGroup::Charges;
  require(chargesGroup.hasCharges(), "ItemGroup::Charges must satisfy hasCharges()");

  ItemType dep;
  dep.group = ItemGroup::Deprecated;
  require(dep.isDeprecated(), "ItemGroup::Deprecated must satisfy isDeprecated()");

  ItemType depot;
  depot.group = ItemGroup::Container;
  depot.item_type = ItemTypeEnum::Depot;
  require(depot.isContainer() && depot.isDepot(),
          "Depot with ItemGroup::Container must satisfy isContainer() and isDepot()");

  ItemType zeroElev;
  zeroElev.flags = ItemFlag::HasElevation;
  zeroElev.elevation = 0;
  require(zeroElev.hasElevation() && zeroElev.elevationPixels() == 0u,
          "HasElevation flag must be decoupled from elevation == 0");
  zeroElev.elevation = 8;
  require(zeroElev.hasElevation() && zeroElev.elevationPixels() == 8u,
          "elevationPixels() must return elevation when HasElevation is set");

  ItemType ext;
  ext.flags = ItemFlag::AllowPickupable | ItemFlag::WrapKit | ItemFlag::DualWielding;
  ext.slot_position = SlotPosition::StoreInbox | SlotPosition::Purse;
  ext.otb_light_level = 4;
  ext.otb_light_color = 215;
  ext.speed_bonus = -12;
  ext.transform_de_equip_to = 3091;
  ext.proficiency_id = 42;
  require(ext.allowPickupable() && ext.isWrapKit() && ext.isDualWielding() &&
              ext.hasSlotPosition(SlotPosition::StoreInbox) &&
              ext.hasSlotPosition(SlotPosition::Purse) &&
              ext.speed_bonus == -12 && ext.transform_de_equip_to == 3091u &&
              ext.proficiency_id == 42u && ext.otb_light_level == 4u &&
              ext.otb_light_color == 215u,
          "New ItemType flags, slots, and fields mismatch");

  ItemType clip, wall, common, top;
  clip.flags = ItemFlag::AlwaysOnBottom;
  clip.always_on_top_order = 1;
  wall.flags = ItemFlag::AlwaysOnBottom;
  wall.always_on_top_order = 2;
  top.flags = ItemFlag::OnTop;
  require(itemStackBucket(&clip) == 1 && itemStackBucket(&wall) == 2 &&
              itemStackBucket(&common) == 3 && itemStackBucket(nullptr) == 3 &&
              itemStackBucket(&top) == 4,
          "itemStackBucket ordering mismatch");
}

void testTileSnapshotAndMapPropertiesUndoRedo() {
  // 1) TileSnapshot round-trip: uint32_t TileFlag, PodiumData::look_type_ex, optional weight
  {
    const Position pos{40, 40, 7};
    Tile src(pos);
    const TileFlag highFlag = static_cast<TileFlag>(
        static_cast<uint32_t>(TileFlag::ProtectionZone) | (1u << 20u));
    src.setFlags(highFlag);

    auto podiumItem = std::make_unique<Item>(37000u);
    PodiumData pd;
    pd.direction = 2u;
    pd.show_platform = false;
    pd.look_type = 128u;
    pd.look_type_ex = 35105u;
    pd.look_mount = 368u;
    podiumItem->setPodiumData(pd);
    src.addItemDirect(std::move(podiumItem));

    auto cr = std::make_unique<Creature>("Dragon", 60, 0, false);
    cr->weight = 0u; // Explicit weight="0" must be preserved distinctly from nullopt
    cr->alternatives.push_back(CreatureAlternative{"Dragon Lord", std::nullopt, 90, 1});
    cr->alternatives.push_back(CreatureAlternative{"Frost Dragon", 35u, 120, 3});
    src.setCreature(std::move(cr));

    const TileSnapshot snap = TileSnapshot::capture(&src, pos);
    const auto restored = snap.restore();
    require(restored != nullptr, "TileSnapshot::restore returned null");
    require(restored->getFlags() == highFlag,
            "TileSnapshot lost upper uint32_t TileFlag bits");
    require(restored->getItemCount() == 1u &&
                restored->getItem(0)->getPodiumData() != nullptr &&
                restored->getItem(0)->getPodiumData()->look_type_ex == 35105u &&
                !restored->getItem(0)->getPodiumData()->show_platform,
            "TileSnapshot lost PodiumData::look_type_ex");
    const Creature *rc = restored->getCreature();
    require(rc && rc->weight.has_value() && *rc->weight == 0u &&
                rc->alternatives.size() == 2u &&
                !rc->alternatives[0].weight.has_value() &&
                rc->alternatives[1].weight.has_value() &&
                *rc->alternatives[1].weight == 35u,
            "TileSnapshot lost optional<uint32_t> Creature / Alternative weights");
  }

  // 2) MapPropertiesSnapshot Undo/Redo for MapFormatProfile + GZIP + items version
  {
    ChunkedMap map;
    map.createNew(128, 128, 1098);
    require(map.getVersion().items_major_version == 3u &&
                map.getVersion().items_minor_version == 57u,
            "3-arg createNew must no longer hardcode items = 1.1");
    require(!map.isCompressed(), "New map must start uncompressed");

    HistoryManager history;
    history.beginOperation("Change map format", ActionType::Properties);
    history.recordMapPropertiesBefore(&map);

    MapFormatProfile next = map.getFormatProfile();
    next.server_family = ServerFamily::Canary;
    next.otbm_version = OtbmVersion::V5;
    next.compress_gzip = true;
    next.use_attribute_map = false;
    next.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
    next.spawn_codec_id = std::string(SpawnCodecs::kCanarySplit);
    next.zone_system_id = std::string(ZoneSystems::kCanary);
    next.fluid_mapping = FluidMapping::Canary;
    map.setFormatProfile(next);

    auto ver = map.getVersion();
    ver.items_major_version = 4u;
    ver.items_minor_version = 4u;
    map.setVersion(ver);
    history.endOperation(&map);

    require(map.isCompressed() &&
                map.getFormatProfile().server_family == ServerFamily::Canary &&
                !map.getFormatProfile().use_attribute_map &&
                map.getVersion().items_major_version == 4u &&
                map.getVersion().items_minor_version == 4u,
            "Map format changes did not apply");

    require(!history.undo(&map).empty(), "Undo map format change failed");
    require(!map.isCompressed() && map.getFormatProfile().server_family == ServerFamily::Tfs &&
                map.getFormatProfile().otbm_version == OtbmVersion::V3 &&
                map.getFormatProfile().fluid_mapping == FluidMapping::Tfs &&
                map.getVersion().items_major_version == 3u && map.getVersion().items_minor_version == 57u,
            "Undo failed to restore MapFormatProfile / GZIP / items version");

    require(!history.redo(&map).empty(), "Redo map format change failed");
    require(map.isCompressed() && map.getFormatProfile().server_family == ServerFamily::Canary &&
                map.getFormatProfile().otbm_version == OtbmVersion::V5 &&
                !map.getFormatProfile().use_attribute_map &&
                map.getVersion().items_major_version == 4u && map.getVersion().items_minor_version == 4u,
            "Redo failed to reapply MapFormatProfile / GZIP / items version");
  }
}

void testPersistenceTemplatesAndOtbmSettings() {
  namespace fs = std::filesystem;

  // 1) OtbmSettings PreSaveValidationMode persistence
  {
    Services::ConfigService cfg;
    Services::OtbmSettings s;
    require(s.pre_save_validation == Services::PreSaveValidationMode::BlockOnErrors,
            "Default PreSaveValidationMode must be BlockOnErrors");
    s.pre_save_validation = Services::PreSaveValidationMode::WarnOnly;
    s.saveToConfig(cfg);
    Services::OtbmSettings loaded;
    loaded.loadFromConfig(cfg);
    require(loaded.pre_save_validation == Services::PreSaveValidationMode::WarnOnly,
            "PreSaveValidationMode config round-trip mismatch");
  }

  // 2) ClientVersionPersistence supports V6 (display 6 -> raw 5)
  {
    const fs::path tmp = fs::temp_directory_path() / "tme_server_format_rules_v6.toml";
    {
      std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
      out << "[[clients]]\nindex = 99\nname = \"V6Test\"\nversion = 1530\n"
             "configType = \"protobuf\"\notbmVersions = [3, 5, 6]\n";
    }
    const auto [versions, def_idx] = Services::ClientVersionPersistence::loadFromToml(tmp);
    std::error_code ec;
    fs::remove(tmp, ec);
    (void)def_idx;
    require(versions.contains(99u) &&
                versions.at(99u).getMapVersionsSupported() == std::vector<uint32_t>({2u, 4u, 5u}),
            "otbmVersions = [3, 5, 6] must parse to raw [2, 4, 5]");
  }

  // 3) clients_templates.toml: 15.30 added & 7.60..7.92 default to [3] (raw=2)
#ifdef SERVER_FORMAT_RULES_SOURCE_DIR
  {
    const fs::path tpl_path = fs::path(SERVER_FORMAT_RULES_SOURCE_DIR) / "clients_templates.toml";
    const auto templates = Services::ClientVersionPersistence::loadTemplatesFromToml(tpl_path);
    bool saw1530 = false;
    int saw760To792 = 0;
    for (const auto &tpl : templates) {
      if (tpl.name == "15.30" && tpl.version == 1530u) {
        saw1530 = true;
        require(tpl.data_source == ItemDataSource::Protobuf && tpl.otb_major == 4u &&
                    tpl.otb_id == 4u && tpl.otbm_versions == std::vector<uint32_t>({2u, 4u}),
                "15.30 template metadata mismatch");
      }
      if (tpl.data_source == ItemDataSource::OTB && tpl.version >= 760u && tpl.version <= 792u) {
        ++saw760To792;
        require(!tpl.otbm_versions.empty() && tpl.otbm_versions.front() == 2u,
                "7.60..7.92 OTB template '" + tpl.name + "' must default otbmVersions to [3] (raw=2)");
      }
      // Every built-in template's resolved defaults must pass its own validateHeaderItems()
      ClientVersion cv(1u, tpl.version, tpl.name, tpl.otb_id);
      cv.setDataSource(tpl.data_source);
      cv.setOtbMajor(tpl.otb_major);
      cv.setMapVersionsSupported(tpl.otbm_versions);
      const MapFormatProfile def_prof = resolveDefaultMapFormatProfile(cv);
      const EffectiveFormatRules rules = resolveFormatRules(def_prof, &cv);
      std::string reason;
      require(rules.validateHeaderItems(rules.default_items_major, rules.default_items_minor,
                                        rules.default_otbm_version, &reason),
              "Template '" + tpl.name + "' resolved defaults failed validateHeaderItems: " + reason);
    }
    require(saw1530 && saw760To792 == 5, "Missing 15.30 or 7.60..7.92 OTB templates");
  }
#endif
}

} // namespace

int main() {
  try {
    testOtbmVersionV6AndHelpers();
    testResolveFormatRulesMatrix();
    testFluidMappingsDetectionAndTranslation();
    testTileInvariantsAndChunkCreatures();
    testItemTypeParityAdditions();
    testTileSnapshotAndMapPropertiesUndoRedo();
    testPersistenceTemplatesAndOtbmSettings();
    ServerFormatRulesHardeningTests::runAll();
    std::cout << "[PASS] ServerFormatRulesTests (all Wave 1 + Wave 6 domain checks passed)\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] ServerFormatRulesTests: " << e.what() << "\n";
    return 1;
  }
}
