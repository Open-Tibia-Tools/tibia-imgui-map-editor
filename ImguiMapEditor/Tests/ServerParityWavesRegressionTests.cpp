#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/WaypointBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/ItemXmlReader.h"
#include "IO/Loader/SourceFragments.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmTileItemPlacement.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ItemDefinitionResolver.h"
#include "Domain/ItemFactory.h"
#include "Services/Map/MapParityFixer.h"
#include "Services/Map/MapParityValidator.h"
#include "Services/Map/MapSavingService.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyValidator.h"
#include "Services/Replace/ReplaceApplyService.h"
#include "Services/TilesetService.h"
#include "Tests/TestTempDir.h"
#include "Tests/XmlClientDataFixture.h"
#include "Tests/TestEntry.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Services;

void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

ClientVersion makeCv(uint32_t ver, uint32_t otb_major, uint32_t otb_minor,
                     ItemDataSource src) {
  ClientVersion cv(1u, ver, std::to_string(ver), otb_minor);
  cv.setOtbMajor(otb_major);
  cv.setDataSource(src);
  return cv;
}

// Wave 1: P0-01 (Canary V2 rejected + waypoints always emitted),
//         P0-02 (TFS max_items_major), P2-01 (is_pre_810 for 8.0 3.3 / 8.10)
void testWave1HeaderAndVersionRules(const fs::path &root) {
  const ClientVersion cvCanary = makeCv(1525u, 4u, 4u, ItemDataSource::Protobuf);
  const MapFormatProfile canaryProfile = resolveDefaultMapFormatProfile(cvCanary);
  const EffectiveFormatRules canaryRules = resolveFormatRules(canaryProfile, &cvCanary);

  require(!canaryRules.supportsOtbmVersion(OtbmVersion::V2),
          "P0-01: Canary supported_otbm_versions_mask must exclude V2");
  require(canaryRules.supportsOtbmVersion(OtbmVersion::V3) &&
              canaryRules.supportsOtbmVersion(OtbmVersion::V5),
          "P0-01: Canary must support V3..V5");

  // Even if a Canary map carries raw V2 header, writer must still emit OTBM_WAYPOINTS
  ChunkedMap forcedV2;
  forcedV2.createNew(32, 32, 1525u, toRawOtbmVersion(OtbmVersion::V2), 4u, 4u, "CanaryV2");
  forcedV2.setFormatProfile(canaryProfile);
  const fs::path v2Path = root / "canary_forced_v2.otbm";
  OtbmWriteOptions wopts;
  wopts.rules = canaryRules;
  const auto wres = OtbmWriter::write(
      v2Path, forcedV2, OtbmVersion::V2, nullptr, OtbmConversionMode::None,
      OtbmWriteTarget::Otbm, nullptr, wopts);
  require(wres.success && wres.diagnostics.emitted_empty_waypoints == 1u,
          "P0-01: Canary writer must always emit OTBM_WAYPOINTS node");

  // P0-02: TFS rejects major > max_items_major (e.g. 4.4)
  const ClientVersion cvTfs1098 = makeCv(1098u, 3u, 57u, ItemDataSource::OTB);
  const MapFormatProfile tfsProfile = resolveDefaultMapFormatProfile(cvTfs1098);
  const EffectiveFormatRules tfsRules = resolveFormatRules(tfsProfile, &cvTfs1098);
  require(tfsRules.max_items_major == 3u,
          "P0-02: TFS max_items_major must cap at 3");
  require(!tfsRules.validateHeaderItems(4u, 4u, OtbmVersion::V3),
          "P0-02: TFS must reject items 4.4");
  require(tfsRules.validateHeaderItems(3u, 57u, OtbmVersion::V3),
          "P0-02: TFS must accept items 3.57");

  // P2-01: TFS 8.0 world.otbm (items 3.3) accepted when client == nullptr, and 8.10 (OTB major 2) accepted
  const EffectiveFormatRules tfsNoClient = resolveFormatRules(tfsProfile, nullptr, 3u, 3u);
  require(tfsNoClient.validateHeaderItems(3u, 3u, OtbmVersion::V3),
          "P2-01: resolveFormatRules(TFS, nullptr, 3, 3) must accept TFS 8.0 world.otbm 3.3");
  const ClientVersion cv810 = makeCv(810u, 2u, 7u, ItemDataSource::OTB);
  const EffectiveFormatRules rules810 =
      resolveFormatRules(resolveDefaultMapFormatProfile(cv810), &cv810);
  require(rules810.validateHeaderItems(2u, 7u, OtbmVersion::V3),
          "P2-01: TFS 8.10 with OTB major 2 must accept 2.7 header");
}

// Wave 1: P0-03 (UnsafeStringBytes Error + undoable fixAllSafe + UI validator guard)
void testWave1StringSanitizationAndValidation() {
  const ClientVersion cvCanary = makeCv(1525u, 4u, 4u, ItemDataSource::Protobuf);
  const MapFormatProfile canaryProfile = resolveDefaultMapFormatProfile(cvCanary);

  ChunkedMap map;
  map.createNew(32, 32, 1525u, toRawOtbmVersion(OtbmVersion::V5), 4u, 4u, "Desc");
  map.setFormatProfile(canaryProfile);
  map.setDescriptions({std::string("Bad\xFE" "Desc")});

  ItemDefinitionStore store;
  ItemType sign;
  sign.server_id = 100u;
  sign.client_id = 100u;
  sign.flags = ItemFlag::CanReadText | ItemFlag::CanWriteText;
  sign.maxTextLen = 200u;
  store.setItems({sign});

  Tile *tile = map.getOrCreateTile({5, 5, 7});
  auto item = std::make_unique<Item>(100u);
  item->setType(store.getItemTypeByServerId(100u));
  item->setText(std::string("Hello\xFFWorld"));
  Item *itemPtr = item.get();
  tile->addItemDirect(std::move(item));

  // PropertyValidator blocks 0xFD..0xFF and >= 8192B on Canary
  const auto caps = Properties::PropertyCapabilityResolver::resolveItemCapabilities(
      *itemPtr, tile, &store, map, nullptr, &cvCanary);
  Properties::ItemPropertyEdit badEdit;
  badEdit.text = std::string("Unsafe\xFD");
  const auto badVal = Properties::PropertyValidator::validateItemEdit(
      map, tile, *itemPtr, caps, badEdit);
  require(badVal.hasErrors(),
          "P0-03: PropertyValidator must reject 0xFD..0xFF bytes on Canary");

  // MapParityValidator flags UnsafeStringBytes as Error + auto-fixable, undoable via HistoryManager
  MapParityValidator validator;
  const auto report = validator.scan(map, &store, 1u, &cvCanary);
  size_t unsafeCount = 0;
  for (const auto &iss : report.issues) {
    if (iss.rule == ParityRuleId::UnsafeStringBytes) {
      require(iss.severity == ParitySeverity::Error && iss.can_auto_fix,
              "P0-03: UnsafeStringBytes must be Error and auto-fixable");
      ++unsafeCount;
    }
  }
  require(unsafeCount == 2u, "P0-03: expected 2 UnsafeStringBytes issues (map desc + item text)");

  History::HistoryManager hist;
  const auto rules = resolveFormatRules(canaryProfile, &cvCanary);
  const auto fixRes = MapParityFixer::fixAllSafe(map, &store, rules, report.issues, &hist);
  require(fixRes.issues_fixed >= 2u, "P0-03: fixAllSafe must sanitize unsafe strings");
  require(map.getDescriptions()[0].find('\xFE') == std::string::npos &&
              map.getTile({5, 5, 7})->getItem(0)->getText().find('\xFF') == std::string::npos,
          "P0-03: sanitized strings must contain no 0xFD..0xFF bytes");

  require(!hist.undo(&map).empty(), "P0-03: undo string sanitization failed");
  require(map.getDescriptions()[0].find('\xFE') != std::string::npos &&
              map.getTile({5, 5, 7})->getItem(0)->getText().find('\xFF') != std::string::npos,
          "P0-03: undo must restore original unsanitized strings");
  require(!hist.redo(&map).empty(), "P0-03: redo string sanitization failed");
  require(map.getTile({5, 5, 7})->getItem(0)->getText().find('\xFF') == std::string::npos,
          "P0-03: redo must re-apply string sanitization");
}

// Wave 2: P0-06 (stackable runes ATTR_COUNT only), P2-08 (count=0->1),
//         P0-08 + P1-03 (Save As fresh sidecars + empty sidecars), P1-02 (tile-less zones)
void testWave2RunesSaveAsAndTilelessZones(const fs::path &root) {
  ItemDefinitionStore store;
  ItemType ground;
  ground.server_id = 100u;
  ground.client_id = 100u;
  ground.group = ItemGroup::Ground;

  ItemType sdRune;
  sdRune.server_id = 2268u;
  sdRune.client_id = 3155u;
  sdRune.item_type = ItemTypeEnum::Rune;
  sdRune.flags = ItemFlag::Stackable | ItemFlag::ClientCharges;
  sdRune.charges = 3u;
  store.setItems({ground, sdRune});

  const ItemType *runeType = store.getItemTypeByServerId(2268u);
  require(!runeType->hasCharges(),
          "P0-06: stackable rune must return hasCharges() == false");

  auto created = ItemFactory::create(2268u, runeType);
  require(created->getCount() == 1u && created->getCharges() == 0u,
          "P0-06: ItemFactory must initialize stackable rune with count=1, charges=0");

  // Save a stack of 50 SD runes (even with stale charges=3 set) -> reload must yield count=50, charges=0
  ChunkedMap map;
  map.createNew(32, 32, 1098u, toRawOtbmVersion(OtbmVersion::V3), 3u, 57u, "Runes");
  Tile *t = map.getOrCreateTile({10, 10, 7});
  t->emplaceGround(100u, store.getItemTypeByServerId(100u));
  auto stack50 = std::make_unique<Item>(2268u);
  stack50->setType(runeType);
  stack50->setCount(50u);
  stack50->setCharges(3u); // stale charges must never be written for stackables
  t->addItemDirect(std::move(stack50));

  const fs::path runePath = root / "stackable_rune.otbm";
  require(OtbmWriter::write(runePath, map).success, "Failed writing stackable rune map");
  const auto rd = OtbmReader::read(runePath, &store);
  require(rd.success && rd.map != nullptr, "Failed reading stackable rune map");
  const Item *loadedRune = rd.map->getTile({10, 10, 7})->getItem(0);
  require(loadedRune && loadedRune->getCount() == 50u && loadedRune->getCharges() == 0u,
          "P0-06: stackable rune round-trip must preserve count=50 without ATTR_CHARGES clobber");

  // P0-08 + P1-03: Save As derives fresh sidecar names and emits empty sidecars
  const auto codecs = ZoneCodecRegistry::createDefault();
  MapSavingService saver(nullptr, &codecs);
  ChunkedMap emptyMap;
  emptyMap.createNew(32, 32, 1098u, toRawOtbmVersion(OtbmVersion::V3), 3u, 57u, "Orig");
  emptyMap.setHouseFile("source-house.xml");
  emptyMap.setSpawnFile("source-spawn.xml");
  const fs::path saveAsPath = root / "copied_map.otbm";
  const auto saveRes = saver.save(saveAsPath, emptyMap,
                                  {.derive_fresh_sidecar_names = true});
  require(saveRes.success, "P0-08/P1-03: Save As failed: " + saveRes.error);
  require(emptyMap.getHouseFile() == "copied_map-house.xml" &&
              emptyMap.getSpawnFile() == "copied_map-spawn.xml",
          "P0-08: Save As must overwrite source sidecar names with new stem");
  require(fs::exists(root / "copied_map-house.xml") &&
              fs::exists(root / "copied_map-spawn.xml") &&
              !fs::exists(root / "source-house.xml") &&
              !fs::exists(root / "source-spawn.xml"),
          "P0-08/P1-03: Save As must write fresh empty sidecars and never touch source sidecars");

  // Issue #50: Regular Save (emit_empty_sidecars=false) on empty TFS & Canary
  // maps always emits required house/spawn sidecars while keeping zones optional.
  ChunkedMap regTfs;
  regTfs.createNew(32, 32, 1098u, toRawOtbmVersion(OtbmVersion::V3), 3u, 57u, "RegTfs");
  const fs::path regTfsPath = root / "reg_empty_tfs.otbm";
  require(saver.save(regTfsPath, regTfs, MapSaveOptions{}).success &&
              fs::exists(root / "reg_empty_tfs-house.xml") &&
              fs::exists(root / "reg_empty_tfs-spawn.xml") &&
              !fs::exists(root / "reg_empty_tfs-zones.xml"),
          "Issue #50: Regular Save on empty TFS must emit -house.xml + -spawn.xml and no -zones.xml");

  ChunkedMap regCanary;
  regCanary.createNew(32, 32, 1525u, toRawOtbmVersion(OtbmVersion::V5), 4u, 4u, "RegCanary");
  MapFormatProfile regCanProf = resolveDefaultProfileForFamily(ServerFamily::Canary);
  regCanProf.zone_system_id.clear();
  regCanary.setFormatProfile(regCanProf);
  const fs::path regCanPath = root / "reg_empty_canary.otbm";
  require(saver.save(regCanPath, regCanary, MapSaveOptions{}).success &&
              fs::exists(root / "reg_empty_canary-house.xml") &&
              fs::exists(root / "reg_empty_canary-monster.xml") &&
              fs::exists(root / "reg_empty_canary-npc.xml") &&
              !fs::exists(root / "reg_empty_canary-zones.xml"),
          "Issue #50: Regular Save on empty Canary must emit -house.xml + -monster.xml + -npc.xml and no -zones.xml when zones disabled");

  // Issue #50: Force-loaded 8.00 (V2/2.7) saved under 10.98 (3.57) upgrades header
  // on disk and in memory; native 10.98 V2/3.57 preserves V2.
  ClientVersion cv1098 = makeCv(1098u, 3u, 57u, ItemDataSource::OTB);
  ChunkedMap old800;
  old800.createNew(32, 32, 800u, toRawOtbmVersion(OtbmVersion::V2), 2u, 7u, "Old800");
  MapFormatProfile oldProf = old800.getFormatProfile();
  oldProf.source = FormatDetectionSource::DetectedFromFile;
  oldProf.otbm_version = OtbmVersion::V2;
  old800.setFormatProfile(oldProf);
  const fs::path oldPath = root / "force_loaded_800.otbm";
  const auto upRes = saver.save(oldPath, old800, {.client_version = &cv1098});
  const auto upHdr = OtbmReader::readHeader(oldPath);
  require(upRes.success && upRes.applied_header_version.changed &&
              upHdr.success &&
              upHdr.version.otbm_version == toRawOtbmVersion(OtbmVersion::V3) &&
              upHdr.version.client_version_major == 3u &&
              upHdr.version.client_version_minor == 57u &&
              old800.getVersion().otbm_version == toRawOtbmVersion(OtbmVersion::V3) &&
              old800.getVersion().items_major_version == 3u &&
              old800.getVersion().items_minor_version == 57u,
          "Issue #50: Force-loaded 8.00 V2/2.7 saved under 10.98 must write and sync V3/3.57");

  ChunkedMap nativeV2;
  nativeV2.createNew(32, 32, 1098u, toRawOtbmVersion(OtbmVersion::V2), 3u, 57u, "NativeV2");
  MapFormatProfile nv2Prof = nativeV2.getFormatProfile();
  nv2Prof.source = FormatDetectionSource::DetectedFromFile;
  nv2Prof.otbm_version = OtbmVersion::V2;
  nativeV2.setFormatProfile(nv2Prof);
  const fs::path nv2Path = root / "native_1098_v2.otbm";
  const auto nv2Res = saver.save(nv2Path, nativeV2, {.client_version = &cv1098});
  const auto nv2Hdr = OtbmReader::readHeader(nv2Path);
  require(nv2Res.success && !nv2Res.applied_header_version.changed &&
              nv2Hdr.success &&
              nv2Hdr.version.otbm_version == toRawOtbmVersion(OtbmVersion::V2),
          "Issue #50: Native 10.98 V2/3.57 must preserve OTBM v2");

  // P1-02: Tile-less zone position survives round-trip in CanaryZoneStore
  const ClientVersion cvCanary = makeCv(1525u, 4u, 4u, ItemDataSource::Protobuf);
  ChunkedMap zoneMap;
  zoneMap.createNew(32, 32, 1525u, toRawOtbmVersion(OtbmVersion::V5), 4u, 4u, "Zones");
  zoneMap.setFormatProfile(resolveDefaultMapFormatProfile(cvCanary));
  auto zstore = std::make_unique<CanaryZoneStore>();
  zstore->addZone(7u, "VoidZone");
  zstore->addZoneId({15, 16, 7}, 7u); // no Domain::Tile exists at (15,16,7)
  zoneMap.setZoneStore(std::move(zstore));

  const fs::path zonePath = root / "tileless_zone.otbm";
  const auto zsave = saver.save(zonePath, zoneMap, {.client_version = &cvCanary});
  require(zsave.success, "P1-02: zone map save failed: " + zsave.error);
  OtbmReadOptions ropts;
  ropts.client_data = &store;
  ropts.zone_codecs = &codecs;
  ropts.rules = resolveFormatRules(zoneMap.getFormatProfile(), &cvCanary);
  const auto zrd = OtbmReader::read(zonePath, ropts);
  require(zrd.success && zrd.map && zrd.map->getCanaryZoneStore() != nullptr,
          "P1-02: zone map reload failed");
  require(zrd.map->getCanaryZoneStore()->hasZoneId({15, 16, 7}, 7u),
          "P1-02: tile-less zone assignment must survive OTBM round-trip");
}

// Wave 3 & 4: P1-06, P1-08, P1-12, P1-13, P1-14, P1-15, P1-16, P2-02, P2-04, P2-09, P2-11, P2-14
void testWave3And4DefinitionsStackAndValidator(const fs::path &root) {
  // P1-06: OTB legacy floorchange bits 8..12 ignored in TfsOtb
  ServerItemFragment otbStair;
  otbStair.server_id = 1388u;
  otbStair.client_id = 1388u;
  otbStair.flags = ItemFlag::FloorChange | ItemFlag::FloorChangeSouth;
  DatResult datRes;
  DatItemFragment datStair;
  datStair.id = 1388u;
  datStair.elevation = 12u;
  datStair.is_vertical = true; // South visual hook in DAT
  datRes.items = {datStair};
  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, {otbStair}, datRes);
  require(!resolved[0].floor_change && !resolved[0].floor_change_south,
          "P1-06: legacy OTB floorchange bits must be cleared in TfsOtb");

  // P1-14 + P1-15: visual elevationPixels & visualHookSouth decoupled from OTB gameplay flags
  require(!resolved[0].hasElevation() && resolved[0].elevationPixels() == 12u,
          "P1-14: elevationPixels() must expose DAT visual elevation without leaking HasElevation");
  require(!resolved[0].hookSouth() && resolved[0].visualHookSouth() &&
              !resolved[0].visualHookEast(),
          "P1-15: visualHookSouth() must use DAT hook without leaking gameplay hookSouth()");

  // P1-08 + P2-11 + P2-14: ItemFlag::Podium survives XML type override; market.category==12 -> Rune; startPhase 254 -> 253
  ProtobufAppearancesDocument doc;
  {
    ProtobufAppearance app;
    app.id = 300u;
    ProtobufFrameGroup fg;
    fg.fixedFrameGroup = PbFixedFrameGroup::ObjectInitial;
    ProtobufSpriteInfo si;
    si.spriteIds = {1u, 2u};
    ProtobufSpriteAnimation anim;
    anim.defaultStartPhase = 254u;
    anim.spritePhases = {{100u, 100u}, {100u, 100u}};
    si.animation = anim;
    fg.spriteInfo = si;
    app.frameGroups.push_back(fg);
    ProtobufAppearanceFlags f;
    f.showOffSocket = true;
    app.flags = f;
    doc.objects.push_back(app);
  }
  {
    ProtobufAppearance app;
    app.id = 301u;
    ProtobufFrameGroup fg;
    fg.fixedFrameGroup = PbFixedFrameGroup::ObjectInitial;
    fg.spriteInfo = ProtobufSpriteInfo{.spriteIds = {3u}};
    app.frameGroups.push_back(fg);
    ProtobufAppearanceFlags f;
    f.market = ProtobufMarketData{.category = PbItemCategory::Runes};
    app.flags = f;
    doc.objects.push_back(app);
  }
  const auto pbDat = ProtobufToDatConverter::convert(doc);
  require(pbDat.success && pbDat.items[0].start_frame == 253u,
          "P2-14: defaultStartPhase 254 must clamp to 253 to avoid sentinel collision");
  auto pbRes = ItemDefinitionResolver::resolve(ItemDataSource::Protobuf, {}, pbDat);
  XmlItemFragment xmlOverride;
  xmlOverride.server_id = 300u;
  xmlOverride.item_type = ItemTypeEnum::Depot;
  ItemDefinitionResolver::mergeXmlOverride(pbRes[0], xmlOverride);
  require(pbRes[0].isPodium(),
          "P1-08: ItemFlag::Podium must remain true even if XML overrides item_type");
  require(pbRes[1].isRune(),
          "P2-11: Protobuf market.category == Runes (12) must map to ItemTypeEnum::Rune");

  // P2-09: Duplicate <item id> in items.xml uses first-wins
  const fs::path dupXml = root / "dup_items.xml";
  {
    std::ofstream out(dupXml, std::ios::binary | std::ios::trunc);
    out << "<items>"
        << "<item id=\"100\" name=\"first name\" />"
        << "<item id=\"100\" name=\"second name\" />"
        << "</items>";
  }
  ClientVersion dupCv;
  fs::path dupOtb;
  TestHarness::writeSyntheticClientDataFiles(
      root / "dup_client",
      {{.server_id = 100u, .client_id = 100u, .group = 1u}},
      {{.minimap_color = 10u, .sprite_id = 1u}},
      dupCv, dupOtb);
  ClientDataService cd;
  require(cd.load(root / "dup_client", dupOtb, dupCv, ItemDataSource::OTB, nullptr, true).success,
          "P2-09: synthetic ClientDataService::load failed");
  require(cd.loadItemData(dupXml), "P2-09: loadItemData failed");
  require(cd.getItemTypeByServerId(100u)->name == "first name",
          "P2-09: duplicate <item id> in items.xml must follow first-wins");

  // P1-12: Tile::repositionItemIfTierChanged re-buckets mutated item
  ItemType commonT; commonT.server_id = 500u;
  ItemType order1T; order1T.server_id = 501u; order1T.flags = ItemFlag::AlwaysOnBottom; order1T.always_on_top_order = 1;
  ItemType onTopT;  onTopT.server_id = 502u;  onTopT.flags = ItemFlag::OnTop;
  Tile tile({1, 1, 7});
  auto iCommon = std::make_unique<Item>(500u); iCommon->setType(&commonT);
  auto iTop = std::make_unique<Item>(502u);    iTop->setType(&onTopT);
  tile.addStackedItem(std::move(iTop));
  tile.addStackedItem(std::move(iCommon));
  require(tile.getItem(0)->getServerId() == 500u && tile.getItem(1)->getServerId() == 502u,
          "P1-12: addStackedItem must place Common before OnTop");
  tile.getItem(1)->setServerId(501u);
  tile.getItem(1)->setType(&order1T);
  const size_t newIdx = tile.repositionItemIfTierChanged(1u);
  require(newIdx == 0u && tile.getItem(0)->getServerId() == 501u &&
              tile.getItem(1)->getServerId() == 500u,
          "P1-12: repositionItemIfTierChanged must move promoted Order1 item to index 0");

  // P1-13: TFS consecutive complex ground replaces G1; standalone ground-border goes to ground
  require(DecideOtbmTileItemPlacement({
              .slot = OtbmItemSlot::ChildNode,
              .is_ground_tile = true,
              .is_border = true,
          }) == OtbmTileItemAction::PlaceAsGround,
          "P1-13: standalone ground-border must go to ground_");
  require(DecideOtbmTileItemPlacement({
              .slot = OtbmItemSlot::ChildNode,
              .tile_has_ground = true,
              .tile_ground_is_complex = true,
              .tile_ground_id = 100u,
              .is_ground_tile = true,
          }) == OtbmTileItemAction::ReplaceGround,
          "P1-13: TFS consecutive 2nd ground must replace complex G1");

  // P1-16: Exact CreateItem rewrite detection (PvP field + TFS 8.60 ring, no TFS 10.98 de-equip false alarm)
  ItemDefinitionStore valStore;
  ItemType pvpField; pvpField.server_id = 1487u; pvpField.client_id = 1487u;
  ItemType ring;     ring.server_id = 2202u;     ring.client_id = 2202u;
  ItemType deEquip;  deEquip.server_id = 4000u;  deEquip.client_id = 4000u; deEquip.transform_de_equip_to = 4001u;
  valStore.setItems({pvpField, ring, deEquip});

  const ClientVersion cvTfs1098 = makeCv(1098u, 3u, 57u, ItemDataSource::OTB);
  ChunkedMap valMap;
  valMap.createNew(32, 32, 1098u, toRawOtbmVersion(OtbmVersion::V3), 3u, 57u, "FirstLine");
  valMap.setFormatProfile(resolveDefaultMapFormatProfile(cvTfs1098));
  valMap.setDescriptions({"FirstLine", "FooterLine"});
  require(valMap.getDescription() == "FirstLine",
          "P2-02: ChunkedMap::getDescription() must return descriptions_.front()");
  Tile *vt = valMap.getOrCreateTile({2, 2, 7});
  auto fItem = std::make_unique<Item>(1487u); fItem->setType(valStore.getItemTypeByServerId(1487u));
  auto dItem = std::make_unique<Item>(4000u); dItem->setType(valStore.getItemTypeByServerId(4000u));
  vt->addItemDirect(std::move(fItem));
  vt->addItemDirect(std::move(dItem));

  MapParityValidator parityVal;
  const auto rep1098 = parityVal.scan(valMap, &valStore, 1u, &cvTfs1098);
  size_t rewriteCount = 0;
  for (const auto &iss : rep1098.issues) {
    if (iss.rule == ParityRuleId::DeEquipTransformItem) ++rewriteCount;
  }
  require(rewriteCount == 1u,
          "P1-16: TFS 10.98 must flag PvP field 1487 and NOT false-alarm on transform_de_equip_to 4000");

  // P2-04: WaypointBrush case-sensitive occupant check
  Tile *wpTile = valMap.getOrCreateTile({4, 4, 7});
  Brushes::WaypointBrush wpBrush;
  Brushes::DrawContext wpCtx{};
  wpCtx.ownerBrushId = 42u;
  wpBrush.setWaypointName("Town");
  require(wpBrush.canDraw(valMap, {4, 4, 7}), "WaypointBrush must allow initial draw");
  require(wpBrush.draw(valMap, wpTile, wpCtx), "WaypointBrush must place 'Town'");
  require(!wpBrush.draw(valMap, wpTile, wpCtx),
          "WaypointBrush must treat same-case 'Town' on same tile as no-op");
  wpBrush.setWaypointName("town");
  require(wpBrush.draw(valMap, wpTile, wpCtx) &&
              valMap.getWaypointAt({4, 4, 7}) != nullptr &&
              valMap.getWaypointAt({4, 4, 7})->name == "town",
          "P2-04: WaypointBrush must treat different-case 'town' as distinct and replace 'Town'");
}

// 10-server parity audit waves: P0-01, P0-02, P1-02, P1-03, P1-04, P1-14, P2-01 Replace
void testTenServerAuditRegressions(const fs::path &root) {
  // P0-01: MaterialsLoadOptions skips bundled items.xml & creatures.xml when user configured custom paths
  {
    const fs::path packDir = root / "p001_pack";
    fs::create_directories(packDir);
    {
      std::ofstream m(packDir / "materials.xml", std::ios::binary | std::ios::trunc);
      m << "<materials>"
        << "<items><include file=\"items.xml\"/></items>"
        << "<creatures><include file=\"creatures.xml\"/></creatures>"
        << "</materials>";
      std::ofstream it(packDir / "items.xml", std::ios::binary | std::ios::trunc);
      it << "<items><item id=\"100\" name=\"BUNDLED_OVERWRITE\"/></items>";
      std::ofstream cr(packDir / "creatures.xml", std::ios::binary | std::ios::trunc);
      cr << "<creatures><creature name=\"BundledGhost\" type=\"monster\" looktype=\"21\"/></creatures>";
    }
    ClientVersion cv;
    fs::path otbPath;
    TestHarness::writeSyntheticClientDataFiles(
        root / "p001_client",
        {{.server_id = 100u, .client_id = 100u, .group = 1u}},
        {{.minimap_color = 10u, .sprite_id = 1u}}, cv, otbPath);
    ClientDataService cd;
    require(cd.load(root / "p001_client", otbPath, cv, ItemDataSource::OTB, nullptr, true).success,
            "P0-01: client load failed");
    Brushes::BrushRegistry reg;
    TilesetService ts(reg);
    ts.setClientDataService(&cd);
    const auto rep = ts.loadMaterials(
        packDir, {},
        MaterialsLoadOptions{.skip_bundled_items = true, .skip_bundled_creatures = true});
    require(rep.ok && !rep.loaded_items && !rep.loaded_creatures &&
                cd.getItemTypeByServerId(100u)->name != "BUNDLED_OVERWRITE" &&
                cd.getCreatureType("BundledGhost") == nullptr,
            "P0-01: skip_bundled_items/creatures must prevent bundled defaults from contaminating catalog");
    // Control: without skip flags, the same pack loads both bundled items.xml and creatures.xml
    const auto repDefault = ts.loadMaterials(packDir, {}, MaterialsLoadOptions{});
    require(repDefault.ok && repDefault.loaded_items && repDefault.loaded_creatures &&
                cd.getItemTypeByServerId(100u)->name == "BUNDLED_OVERWRITE" &&
                cd.getCreatureType("BundledGhost") != nullptr,
            "P0-01 control: default loadMaterials must load bundled items and creatures");
  }

  // P0-02: OtbmIdConverter filters disallowed attrs & translates fluids (TFS -> Canary)
  {
    ItemDefinitionStore convStore;
    ItemType g; g.server_id = 100; g.client_id = 3100; g.group = ItemGroup::Ground;
    ItemType vial; vial.server_id = 2006; vial.client_id = 2874; vial.group = ItemGroup::Fluid;
    ItemType pod; pod.server_id = 203; pod.client_id = 3203; pod.item_type = ItemTypeEnum::Podium;
    convStore.setItems({g, vial, pod});

    ChunkedMap src;
    src.createNew(32, 32, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
    Tile *t = src.getOrCreateTile({5, 5, 7});
    t->emplaceGround(100, convStore.getItemTypeByServerId(100));
    auto blood = std::make_unique<Item>(2006, LIQUID_BLOOD); // TFS 2 -> Canary 5
    blood->setType(convStore.getItemTypeByServerId(2006));
    t->addItemDirect(std::move(blood));
    auto wine = std::make_unique<Item>(2006, LIQUID_WINE);   // TFS 15 -> Canary 2
    wine->setType(convStore.getItemTypeByServerId(2006));
    t->addItemDirect(std::move(wine));
    auto pitem = std::make_unique<Item>(203);
    pitem->setType(convStore.getItemTypeByServerId(203));
    pitem->setActionId(777);
    pitem->setDuration(9000);
    pitem->setTier(3u);
    pitem->setPodiumData(PodiumData{.look_type = 128u});
    t->addItemDirect(std::move(pitem));

    const fs::path inP = root / "p002_tfs.otbm";
    const fs::path outP = root / "p002_canary.otbm";
    require(OtbmWriter::write(inP, src, OtbmVersion::V3, &convStore).success,
            "P0-02: write TFS source failed");

    const ClientVersion cvCanary = makeCv(1525u, 4u, 4u, ItemDataSource::Protobuf);
    const MapFormatProfile canaryProfile = resolveDefaultMapFormatProfile(cvCanary);
    const EffectiveFormatRules canaryRules =
        resolveFormatRules(canaryProfile, &cvCanary);
    OtbmConvertTarget convTarget;
    convTarget.profile = canaryProfile;
    convTarget.items_major = 4u;
    convTarget.items_minor = 4u;
    const auto cres = OtbmIdConverter::convert(
        inP, outP, ConversionDirection::ServerToClient, &convStore,
        {.rules = canaryRules, .target = convTarget});
    require(cres.success && cres.items_converted == 4u,
            "P0-02: OtbmIdConverter with target_rules failed: " + cres.error);

    ItemDefinitionStore canStore;
    ItemType cg; cg.server_id = 3100; cg.client_id = 3100; cg.group = ItemGroup::Ground;
    ItemType cvial; cvial.server_id = 2874; cvial.client_id = 2874; cvial.group = ItemGroup::Fluid;
    ItemType cpod; cpod.server_id = 3203; cpod.client_id = 3203; cpod.item_type = ItemTypeEnum::Podium;
    canStore.setItems({cg, cvial, cpod});
    const auto rd = OtbmReader::read(outP, &canStore);
    require(rd.success && rd.map != nullptr, "P0-02: reload converted Canary OTBM failed");
    const Tile *rt = rd.map->getTile({5, 5, 7});
    require(rt && rt->getItemCount() == 3u &&
                rt->getItem(0)->getSubtype() == SequentialFluids::kBlood &&
                rt->getItem(1)->getSubtype() == SequentialFluids::kWine &&
                rt->getItem(2)->getActionId() == 777u &&
                rt->getItem(2)->getDuration() == 0u &&
                rt->getItem(2)->getTier() == 0u &&
                !rt->getItem(2)->hasPodiumOutfit(),
            "P0-02: OtbmIdConverter must translate fluids and strip disallowed Canary attrs");

    // In-place conversion (input_path == output_path) must stage atomically without truncating source.
    const fs::path inPlaceP = root / "p002_inplace.otbm";
    fs::copy_file(inP, inPlaceP, fs::copy_options::overwrite_existing);
    const auto inPlaceRes = OtbmIdConverter::convert(
        inPlaceP, inPlaceP, ConversionDirection::ServerToClient, &convStore,
        {.rules = canaryRules, .target = convTarget});
    require(inPlaceRes.success && inPlaceRes.items_converted == 4u,
            "In-place OtbmIdConverter must succeed without truncating source: " +
                inPlaceRes.error);
    const auto rdInPlace = OtbmReader::read(inPlaceP, &canStore);
    require(rdInPlace.success && rdInPlace.map &&
                rdInPlace.map->getTile({5, 5, 7}) &&
                rdInPlace.map->getTile({5, 5, 7})->getItemCount() == 3u &&
                rdInPlace.map->getTile({5, 5, 7})->getItem(2)->getActionId() == 777u,
            "In-place OtbmIdConverter output must reload identically");
  }

  // P1-02 (ATTR_COUNT=5 on non-stackable chargeable sets charges=5) + P1-03 (cask charges cap=65535)
  // + P1-04 (tags 40/41 gated by rules.allowsItemAttr on read)
  {
    ItemDefinitionStore store;
    ItemType g; g.server_id = 100; g.client_id = 100; g.group = ItemGroup::Ground;
    ItemType cask; cask.server_id = 2500; cask.client_id = 2500; cask.group = ItemGroup::Charges; cask.charges = 1000u;
    ItemType pod; pod.server_id = 2501; pod.client_id = 2501; pod.item_type = ItemTypeEnum::Podium;
    store.setItems({g, cask, pod});

    const fs::path rawP = root / "p102_p104.otbm";
    {
      NodeFileWriteHandle w(rawP, "OTBM");
      w.startNode(0);
      w.writeU32(toRawOtbmVersion(OtbmVersion::V3));
      w.writeU16(32); w.writeU16(32); w.writeU32(3u); w.writeU32(20u);
      w.startNode(static_cast<uint8_t>(OtbmNode::MapData));
      w.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
      w.writeU16(5); w.writeU16(5); w.writeU8(7);
      w.startNode(static_cast<uint8_t>(OtbmNode::Tile));
      w.writeU8(0); w.writeU8(0);
      w.startNode(static_cast<uint8_t>(OtbmNode::Item));
      w.writeU16(2500);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Count)); w.writeU8(5);
      w.endNode();
      w.startNode(static_cast<uint8_t>(OtbmNode::Item));
      w.writeU16(2501);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::Tier)); w.writeU8(4);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::ActionId)); w.writeU16(888);
      w.endNode();
      w.startNode(static_cast<uint8_t>(OtbmNode::Item));
      w.writeU16(2501);
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::PodiumOutfit));
      for (int b = 0; b < 15; ++b) w.writeU8(static_cast<uint8_t>(b + 1));
      w.writeU8(static_cast<uint8_t>(OtbmAttribute::ActionId)); w.writeU16(999);
      w.endNode();
      w.endNode(); w.endNode(); w.endNode(); w.endNode();
      w.close();
    }

    const ClientVersion cv860 = makeCv(860u, 3u, 20u, ItemDataSource::OTB);
    OtbmReadOptions ropts;
    ropts.client_data = &store;
    ropts.rules = resolveFormatRules(resolveDefaultMapFormatProfile(cv860), &cv860, 3u, 20u);
    const auto rd = OtbmReader::read(rawP, ropts);
    require(rd.success && rd.map != nullptr, "P1-02/P1-04: read failed");
    const Tile *lt = rd.map->getTile({5, 5, 7});
    require(lt && lt->getItemCount() == 3u, "P1-02/P1-04: expected 3 items");
    require(lt->getItem(0)->getCharges() == 5u && lt->getItem(0)->getSubtype() == 5u,
            "P1-02: OTBM_ATTR_COUNT=5 on non-stackable chargeable item must populate charges=5");
    require(lt->getItem(1)->getTier() == 0u && lt->getItem(1)->hasOpaqueAttributes() &&
                lt->getItem(1)->getActionId() == 888u,
            "Gated attr 41 (Tier) must preserve opaque byte without swallowing trailing ActionId");
    require(!lt->getItem(2)->hasPodiumOutfit() && lt->getItem(2)->hasOpaqueAttributes() &&
                lt->getItem(2)->getActionId() == 999u,
            "Gated attr 40 (PodiumOutfit) must preserve 15 opaque bytes without swallowing trailing ActionId");

    // P1-03: non-stackable chargeable cask gets kMaxExtraCharges (65535), not kMaxStackCount (100)
    const auto caps = Properties::PropertyCapabilityResolver::resolveItemCapabilities(
        *lt->getItem(0), lt, &store, *rd.map, nullptr, &cv860);
    require(caps.has_charges && caps.max_count_or_charges == Properties::kMaxExtraCharges,
            "P1-03: non-stackable chargeable item must allow up to 65535 charges (not 100)");

    // P2-01 Replace: swapping chargeable item -> plain item clears stale charges
    ItemType plain; plain.server_id = 2502; plain.client_id = 2502;
    ItemDefinitionStore repStore;
    repStore.setItems({g, cask, plain});
    Tile repTile({1, 1, 7});
    auto chg = std::make_unique<Item>(2500);
    chg->setType(repStore.getItemTypeByServerId(2500));
    chg->setCharges(75);
    const uint64_t iid = chg->getInstanceId();
    repTile.addItemDirect(std::move(chg));
    Domain::Replace::PlannedTileOps ops;
    ops.pos = {1, 1, 7};
    ops.ops.push_back(Domain::Replace::PlannedItemOp{
        .kind = Domain::Replace::PlannedOpKind::Replace,
        .location = Domain::Replace::PlannedItemTarget{
            .kind = Domain::Replace::ItemLocationKind::Stack,
            .stack_index = 0u,
            .entity_instance_id = iid,
        },
        .source_id = 2500u,
        .target_id = 2502u,
    });
    const auto repOut =
        MapEditor::Services::Replace::ReplaceApplyService::applyPlannedOpsToTile(
            repTile, ops, repStore);
    require(repOut.replaced_count == 1u && repTile.getItem(0)->getServerId() == 2502u &&
                repTile.getItem(0)->getCharges() == 0u,
            "P2-01: ReplaceApplyService must clear stale charges when target is non-chargeable");
  }

  // P1-14: ClientVersionRegistry::findBestMatch(3, 3) falls back to installed 8.00 OTB client
  {
    ClientVersionRegistry reg;
    ClientVersion c800(1, 800, "8.00", 7);
    c800.setOtbMajor(2);
    c800.setDataSource(ItemDataSource::OTB);
    ClientVersion c1098(2, 1098, "10.98", 57);
    c1098.setOtbMajor(3);
    c1098.setDataSource(ItemDataSource::OTB);
    require(reg.addClient(c800) && reg.addClient(c1098), "P1-14: addClient failed");
    const ClientVersion *m = reg.findBestMatch(3u, 3u);
    require(m != nullptr && m->getVersion() == 800u,
            "P1-14: findBestMatch(3, 3) must match installed 8.00 OTB client");
  }
}

} // namespace

TME_TEST_MAIN(ServerParityWavesRegressionTests) {
  try {
    TestHarness::ScopedTempDir tmp("tme_server_parity_waves");
    testWave1HeaderAndVersionRules(tmp.path);
    testWave1StringSanitizationAndValidation();
    testWave2RunesSaveAsAndTilelessZones(tmp.path);
    testWave3And4DefinitionsStackAndValidator(tmp.path);
    testTenServerAuditRegressions(tmp.path);
    std::cout << "ServerParityWavesRegressionTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "ServerParityWavesRegressionTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
