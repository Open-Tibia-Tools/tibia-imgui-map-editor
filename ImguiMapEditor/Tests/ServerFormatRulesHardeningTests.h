#pragma once

#include "Domain/BitmaskEnum.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "Domain/Zones/IZoneStore.h"
#include "Services/ClientVersionPersistence.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ServerFormatRulesHardeningTests {

using namespace MapEditor;
using namespace MapEditor::Domain;

inline void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

class DummyCustomZoneStore final : public IZoneStore {
public:
  static constexpr std::string_view kId = "custom_hardening_zone";

  [[nodiscard]] std::string_view systemId() const noexcept override {
    return kId;
  }
  [[nodiscard]] std::unique_ptr<IZoneStore> clone() const override {
    return std::make_unique<DummyCustomZoneStore>();
  }
  void clear() override {}
  [[nodiscard]] bool empty() const noexcept override { return true; }
  [[nodiscard]] bool hasDataAt(const Position &) const noexcept override {
    return false;
  }
  [[nodiscard]] std::unique_ptr<IZoneClipboardPayload> extractClipboardPayload(
      std::span<const Position>, const Position &) const override {
    return nullptr;
  }
  bool applyClipboardPayload(const IZoneClipboardPayload &, const Position &,
                             bool) override {
    return false;
  }
  void clearPositions(std::span<const Position>) override {}
  void beginHistoryRecording() override {}
  void recordPositionsBefore(std::span<const Position>) override {}
  void recordMetadataBefore() override {}
  [[nodiscard]] std::unique_ptr<IZoneDelta> finishHistoryRecording() override {
    return nullptr;
  }
  void cancelHistoryRecording() override {}
  void collectOverlayPrimitives(
      int32_t, int32_t, int32_t, int32_t, int16_t,
      std::vector<ZoneOverlayPrimitive> &) const override {}
};

inline void testCrossFamilyClientVersionGuardInResolveFormatRules() {
  ClientVersion canary1525(1, 1525, "15.25", 4);
  canary1525.setDataSource(ItemDataSource::Protobuf);
  canary1525.setOtbMajor(4);

  ClientVersion tfs1098(2, 1098, "10.98", 57);
  tfs1098.setDataSource(ItemDataSource::OTB);
  tfs1098.setOtbMajor(3);

  ClientVersion srv770(3, 770, "7.7-srv", 0);
  srv770.setDataSource(ItemDataSource::SRV);

  // 1) TFS 8.60 profile + Canary 15.25 ClientVersion* MUST ignore client_version
  MapFormatProfile tfs_prof;
  tfs_prof.server_family = ServerFamily::Tfs;
  tfs_prof.otbm_version = OtbmVersion::V3;
  const EffectiveFormatRules tfs_null = resolveFormatRules(tfs_prof, nullptr);
  const EffectiveFormatRules tfs_with_canary =
      resolveFormatRules(tfs_prof, &canary1525);
  require(tfs_with_canary.server_family == ServerFamily::Tfs &&
              tfs_with_canary.podium_encoding == tfs_null.podium_encoding &&
              tfs_with_canary.allowsItemAttr(ItemAttrMask::PodiumOutfit) ==
                  tfs_null.allowsItemAttr(ItemAttrMask::PodiumOutfit) &&
              tfs_with_canary.allowsItemAttr(ItemAttrMask::Tier) ==
                  tfs_null.allowsItemAttr(ItemAttrMask::Tier) &&
              !tfs_with_canary.allowsItemAttr(ItemAttrMask::AttributeMap) &&
              tfs_with_canary.default_items_major == tfs_null.default_items_major &&
              tfs_with_canary.default_items_minor == tfs_null.default_items_minor &&
              tfs_with_canary.warns_on_gzip_compression &&
              tfs_with_canary.render_invalidates_deprecated_items,
          "Cross-family Canary ClientVersion* must be ignored for TFS profile");

  // 2) TFS profile + SRV ClientVersion* MUST ignore client_version
  const EffectiveFormatRules tfs_with_srv = resolveFormatRules(tfs_prof, &srv770);
  require(tfs_with_srv.supports_charges_u16 == tfs_null.supports_charges_u16 &&
              tfs_with_srv.default_items_major == tfs_null.default_items_major,
          "Cross-family SRV ClientVersion* must be ignored for TFS profile");

  // 3) Canary profile + TFS 10.98 ClientVersion* MUST ignore client_version
  MapFormatProfile canary_prof = resolveDefaultMapFormatProfile(canary1525);
  const EffectiveFormatRules canary_null =
      resolveFormatRules(canary_prof, nullptr);
  const EffectiveFormatRules canary_with_tfs =
      resolveFormatRules(canary_prof, &tfs1098);
  require(canary_with_tfs.server_family == ServerFamily::Canary &&
              canary_with_tfs.podium_encoding ==
                  PodiumWireEncoding::CanaryAttributeMap128 &&
              canary_with_tfs.allowsItemAttr(ItemAttrMask::AttributeMap) &&
              !canary_with_tfs.warns_on_gzip_compression &&
              canary_with_tfs.default_items_major ==
                  canary_null.default_items_major &&
              canary_with_tfs.default_items_minor ==
                  canary_null.default_items_minor &&
              canary_with_tfs.toRenderParityFlags().disallow_deprecated_items ==
                  canary_with_tfs.render_invalidates_deprecated_items,
          "Cross-family TFS ClientVersion* must be ignored for Canary profile");

  // 4) SRV profile + TFS 10.98 ClientVersion* MUST ignore client_version
  MapFormatProfile srv_prof = resolveDefaultMapFormatProfile(srv770);
  const EffectiveFormatRules srv_with_tfs =
      resolveFormatRules(srv_prof, &tfs1098);
  require(srv_with_tfs.server_family == ServerFamily::Srv &&
              srv_with_tfs.supports_v1_inline_count &&
              !srv_with_tfs.supports_charges_u16 &&
              srv_with_tfs.warns_on_gzip_compression,
          "Cross-family TFS ClientVersion* must be ignored for SRV profile");
}

inline void testCanonicalHeaderInferenceAndSummaryFormatting() {
  // Canary V5 uncompressed
  {
    OtbmHeaderFacts f{};
    f.otbm_version = OtbmVersion::V5;
    f.items_major = 4u;
    f.items_minor = 4u;
    const MapFormatProfile p = inferHeaderFormatProfile(f);
    require(p.server_family == ServerFamily::Canary && p.use_attribute_map &&
                !p.compress_gzip && p.usesSplitSpawns() &&
                p.zone_system_id.empty() &&
                p.fluid_mapping == FluidMapping::Canary,
            "inferHeaderFormatProfile V5 uncompressed mismatch");
  }

  // GZIP without attr 128 -> ServerFamily::Crystal (compress_gzip = true, use_attribute_map = false)
  {
    OtbmHeaderFacts f{};
    f.otbm_version = OtbmVersion::V5;
    f.items_major = 4u;
    f.items_minor = 4u;
    f.has_parsed_header = true;
    f.is_compressed = true;
    f.saw_attribute_map_128 = false;
    const MapFormatProfile p = inferHeaderFormatProfile(f);
    require(p.server_family == ServerFamily::Crystal && p.compress_gzip &&
                !p.use_attribute_map,
            "inferHeaderFormatProfile GZIP without attr 128 must infer Crystal with AttributeMap off");
  }

  // Canary V3 with ExtZoneFile (even if items 3.57)
  {
    OtbmHeaderFacts f{};
    f.otbm_version = OtbmVersion::V3;
    f.items_major = 3u;
    f.items_minor = 57u;
    f.has_ext_zone_file = true;
    const MapFormatProfile p = inferHeaderFormatProfile(f);
    require(p.server_family == ServerFamily::Canary && p.use_attribute_map &&
                p.zone_system_id == ZoneSystems::kCanary,
            "inferHeaderFormatProfile V3 + ExtZoneFile must infer Canary");
  }

  // TFS V3 with TFS tile zones
  {
    OtbmHeaderFacts f{};
    f.otbm_version = OtbmVersion::V3;
    f.items_major = 3u;
    f.items_minor = 57u;
    f.saw_tfs_tile_zones = true;
    const MapFormatProfile p = inferHeaderFormatProfile(f);
    require(p.server_family == ServerFamily::Tfs && !p.usesSplitSpawns() &&
                p.zone_system_id == ZoneSystems::kTfs &&
                p.fluid_mapping == FluidMapping::Tfs,
            "inferHeaderFormatProfile TFS + saw_tfs_tile_zones mismatch");
  }

  // Summary helpers: concise summary MUST display Canary Zones (never hide them)
  MapFormatProfile canary_prof;
  canary_prof.server_family = ServerFamily::Canary;
  canary_prof.otbm_version = OtbmVersion::V5;
  canary_prof.use_attribute_map = true;
  canary_prof.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
  canary_prof.zone_system_id = std::string(ZoneSystems::kCanary);
  canary_prof.fluid_mapping = FluidMapping::Canary;

  const std::string concise = formatMapConciseSummary(canary_prof);
  require(concise.find("Canary") != std::string::npos &&
              concise.find("OTBM v5") != std::string::npos &&
              concise.find("Canary Zones") != std::string::npos,
          "formatMapConciseSummary must display Canary Zones cleanly, got: " +
              concise);

  const std::string full = formatMapSummaryLine(canary_prof, 1525u, 4u, 4u);
  require(full.find("Canary (15.25)") != std::string::npos &&
              full.find("Items 4.4") != std::string::npos &&
              full.find("AttrMap 128") != std::string::npos &&
              full.find("Canary Zones") != std::string::npos,
          "formatMapSummaryLine mismatch: " + full);

  require(formatClientVersionShort(1098u) == "10.98" &&
              formatClientVersionShort(1525u) == "15.25" &&
              defaultFluidForFamily(ServerFamily::Canary) == FluidMapping::Canary &&
              defaultFluidForFamily(ServerFamily::Srv) == FluidMapping::Srv &&
              defaultFluidForFamily(ServerFamily::Tfs) == FluidMapping::Tfs &&
              fluidMappingDisplayName(FluidMapping::Canary) == "Canary" &&
              spawnModeDisplayName(SpawnStorageMode::SplitMonsterNpc) ==
                  "Split (-monster.xml / -npc.xml)" &&
              spawnModeDisplayName(SpawnStorageMode::Unified) ==
                  "Unified (-spawn.xml)" &&
              zoneSystemDisplayName(ZoneSystems::kCanary) == "Canary Zones" &&
              zoneSystemDisplayName(ZoneSystems::kTfs) == "TFS Zones" &&
              zoneSystemDisplayName("") == "No Zones",
          "Canonical FormatRules display helpers mismatch");
}

inline void testChunkedMapInstanceIdCreateNewAndZoneFactory() {
  ChunkedMap m1;
  ChunkedMap m2;
  require(m1.getInstanceId() > 0u && m2.getInstanceId() > m1.getInstanceId(),
          "ChunkedMap::getInstanceId() must be strictly monotonic across instances");

  m1.createNew(64, 64, 1525u, toRawOtbmVersion(OtbmVersion::V5), 4u, 4u);
  require(m1.getFormatProfile().server_family == ServerFamily::Canary &&
              m1.getFormatProfile().zone_system_id == ZoneSystems::kCanary &&
              m1.getFormatProfile().usesSplitSpawns(),
          "ChunkedMap::createNew(Canary V5) must match resolveDefaultMapFormatProfile (zone_system_id='canary')");

  const auto cloned = m1.clone();
  require(cloned != nullptr && cloned->getInstanceId() > m2.getInstanceId() &&
              cloned->getInstanceId() != m1.getInstanceId(),
          "ChunkedMap::clone() must assign a fresh monotonic instance_id");

  // Parameterized ensureZoneStoreForProfile(factory) instantiates custom IZoneStore
  ChunkedMap custom_map;
  MapFormatProfile custom_prof;
  custom_prof.zone_system_id = std::string(DummyCustomZoneStore::kId);
  custom_map.setFormatProfile(custom_prof);
  custom_map.ensureZoneStoreForProfile(
      [](std::string_view id) -> std::unique_ptr<IZoneStore> {
        if (id == DummyCustomZoneStore::kId) {
          return std::make_unique<DummyCustomZoneStore>();
        }
        return nullptr;
      });
  require(custom_map.getZoneStore() != nullptr &&
              custom_map.getZoneStore()->systemId() ==
                  DummyCustomZoneStore::kId,
          "ensureZoneStoreForProfile(factory) must instantiate custom IZoneStore");

  // BitmaskEnum concept-constrained operators
  TileFlag tf = TileFlag::ProtectionZone | TileFlag::NoPvp;
  tf |= TileFlag::Refresh;
  tf &= ~TileFlag::NoPvp;
  require(hasFlag(tf, TileFlag::ProtectionZone) &&
              hasFlag(tf, TileFlag::Refresh) && !hasFlag(tf, TileFlag::NoPvp),
          "Domain/BitmaskEnum TileFlag operators failed");
  ItemFlag itf = ItemFlag::Moveable | ItemFlag::Pickupable;
  itf ^= ItemFlag::Pickupable;
  require(hasFlag(itf, ItemFlag::Moveable) &&
              !hasFlag(itf, ItemFlag::Pickupable),
          "Domain/BitmaskEnum ItemFlag XOR operator failed");
}

inline void testAllClientTemplatesConsistency() {
#ifdef SERVER_FORMAT_RULES_SOURCE_DIR
  const auto tpl_path =
      std::filesystem::path(SERVER_FORMAT_RULES_SOURCE_DIR) /
      "clients_templates.toml";
  const auto templates =
      Services::ClientVersionPersistence::loadTemplatesFromToml(tpl_path);
  require(templates.size() >= 140u,
          "Expected all client templates in clients_templates.toml");
  bool saw_dat = false;
  bool saw_assets = false;
  bool saw1530 = false;
  int saw760To792 = 0;
  for (const auto &tpl : templates) {
    const bool supports_v3 =
        std::find(tpl.otbm_versions.begin(), tpl.otbm_versions.end(), 2u) !=
        tpl.otbm_versions.end();
    require(supports_v3,
            "Template '" + tpl.name + "' must support OTBM v3 (raw=2)");
    if (tpl.data_source == ItemDataSource::Protobuf && tpl.version >= 1330u) {
      require(!tpl.otbm_versions.empty() && tpl.otbm_versions.front() == 4u,
              "Protobuf >= 13.30 template '" + tpl.name + "' must default to OTBM v5 (raw=4)");
    } else {
      require(!tpl.otbm_versions.empty() && tpl.otbm_versions.front() == 2u,
              "Template '" + tpl.name + "' must default to OTBM v3 (raw=2)");
    }
    if (tpl.name == "12.86-dat") {
      saw_dat = true;
      require(tpl.otb_major == 3u && tpl.otb_id == 62u,
              "12.86-dat must have otbMajor=3, otbId=62");
    } else if (tpl.name == "12.86-assets") {
      saw_assets = true;
      require(tpl.otb_major == 3u && tpl.otb_id == 62u,
              "12.86-assets must have otbMajor=3, otbId=62");
    } else if (tpl.name == "15.30" && tpl.version == 1530u) {
      saw1530 = true;
      require(tpl.data_source == ItemDataSource::Protobuf &&
                  tpl.otb_major == 4u && tpl.otb_id == 4u &&
                  tpl.otbm_versions == std::vector<uint32_t>({4u, 3u, 2u}),
              "15.30 template metadata mismatch");
    }
    if (tpl.data_source == ItemDataSource::OTB && tpl.version >= 760u &&
        tpl.version <= 792u) {
      ++saw760To792;
    }
    ClientVersion cv(1u, tpl.version, tpl.name, tpl.otb_id);
    cv.setDataSource(tpl.data_source);
    cv.setOtbMajor(tpl.otb_major);
    cv.setMapVersionsSupported(tpl.otbm_versions);
    const MapFormatProfile def_prof = resolveDefaultMapFormatProfile(cv);
    const EffectiveFormatRules rules = resolveFormatRules(def_prof, &cv);
    std::string reason;
    require(rules.validateHeaderItems(rules.default_items_major,
                                      rules.default_items_minor,
                                      rules.default_otbm_version, &reason),
            "Template '" + tpl.name +
                "' resolved defaults failed validateHeaderItems: " + reason);
  }
  require(saw_dat && saw_assets && saw1530 && saw760To792 == 5,
          "Missing expected 12.86, 15.30, or 7.60..7.92 templates");
#endif
}

inline void runAll() {
  testCrossFamilyClientVersionGuardInResolveFormatRules();
  testCanonicalHeaderInferenceAndSummaryFormatting();
  testChunkedMapInstanceIdCreateNewAndZoneFactory();
  testAllClientTemplatesConsistency();
}

} // namespace ServerFormatRulesHardeningTests
