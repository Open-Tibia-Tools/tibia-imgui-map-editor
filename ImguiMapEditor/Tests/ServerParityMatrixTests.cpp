#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/Map/MapParityTypes.h"
#include "Services/Map/MapParityValidator.h"
#include "Services/Map/MapSavingService.h"
#include "Tests/RealServerSmokeCases.h"
#include "Tests/ServerParityMatrixExtraCases.h"
#include "Tests/TestTempDir.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Services;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

std::string readTextFile(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
}

bool hasGzipMagic(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  if (!in.is_open()) return false;
  unsigned char b[2]{};
  in.read(reinterpret_cast<char *>(b), 2);
  return in.gcount() == 2 && b[0] == 0x1Fu && b[1] == 0x8Bu;
}

ClientVersion makeCv(uint32_t idx, uint32_t ver, const char *name,
                     uint32_t otb_minor, uint32_t otb_major,
                     ItemDataSource src) {
  ClientVersion cv(idx, ver, name, otb_minor);
  cv.setDataSource(src);
  cv.setOtbMajor(otb_major);
  return cv;
}

ItemDefinitionStore makeMatrixStore() {
  ItemDefinitionStore store;
  std::vector<ItemType> items;
  auto add = [&](uint32_t sid, uint32_t cid, ItemGroup grp,
                 ItemFlag flags = ItemFlag::None,
                 ItemTypeEnum itype = ItemTypeEnum::None,
                 const char *name = "item") {
    ItemType t;
    t.server_id = sid;
    t.client_id = cid;
    t.group = grp;
    t.flags = flags;
    t.item_type = itype;
    t.name = name;
    items.push_back(std::move(t));
  };
  add(100, 3100, ItemGroup::Ground, ItemFlag::None, ItemTypeEnum::None, "grass");
  add(200, 3200, ItemGroup::None, ItemFlag::Unpassable, ItemTypeEnum::None, "pillar");
  add(201, 3201, ItemGroup::None, ItemFlag::Stackable, ItemTypeEnum::None, "gold");
  add(202, 3202, ItemGroup::Charges, ItemFlag::ClientCharges, ItemTypeEnum::Rune, "sd_rune");
  add(203, 3203, ItemGroup::None, ItemFlag::None, ItemTypeEnum::Podium, "podium");
  add(2006, 2874, ItemGroup::Fluid, ItemFlag::None, ItemTypeEnum::None, "vial");
  add(2016, 2886, ItemGroup::Splash, ItemFlag::None, ItemTypeEnum::None, "splash");
  add(70000, 70000, ItemGroup::None, ItemFlag::None, ItemTypeEnum::None, "ext_item");
  store.setItems(std::move(items));
  return store;
}

ItemDefinitionStore makeCanaryIdStore() {
  ItemDefinitionStore store;
  std::vector<ItemType> items;
  auto add = [&](uint32_t id, ItemGroup grp, ItemFlag flags = ItemFlag::None,
                 ItemTypeEnum itype = ItemTypeEnum::None,
                 const char *name = "item") {
    ItemType t;
    t.server_id = id;
    t.client_id = id;
    t.group = grp;
    t.flags = flags;
    t.item_type = itype;
    t.name = name;
    items.push_back(std::move(t));
  };
  add(3100, ItemGroup::Ground, ItemFlag::None, ItemTypeEnum::None, "grass");
  add(3200, ItemGroup::None, ItemFlag::Unpassable, ItemTypeEnum::None, "pillar");
  add(3201, ItemGroup::None, ItemFlag::Stackable, ItemTypeEnum::None, "gold");
  add(3202, ItemGroup::Charges, ItemFlag::ClientCharges, ItemTypeEnum::Rune, "sd_rune");
  add(3203, ItemGroup::None, ItemFlag::None, ItemTypeEnum::Podium, "podium");
  add(2874, ItemGroup::Fluid, ItemFlag::None, ItemTypeEnum::None, "vial");
  add(2886, ItemGroup::Splash, ItemFlag::None, ItemTypeEnum::None, "splash");
  add(70000, ItemGroup::None, ItemFlag::None, ItemTypeEnum::None, "ext_item");
  store.setItems(std::move(items));
  return store;
}

Tile *putGround(ChunkedMap &map, const ItemDefinitionStore &store,
                Position pos, uint32_t gid = 100u) {
  Tile *t = map.getOrCreateTile(pos);
  t->emplaceGround(gid, store.getItemTypeByServerId(gid));
  return t;
}

// 1) TFS < 800 save via MapSavingService with ClientVersion (supports_charges_u16 = false)
//    plus cross-family ClientVersion guard on normal save().
void testTfsPre800AndCrossFamilyClientGuard(const fs::path &root,
                                            const ItemDefinitionStore &store) {
  const auto codecs = ZoneCodecRegistry::createDefault();
  const ClientVersion cv792 = makeCv(1, 792, "7.92", 3, 2, ItemDataSource::OTB);
  const ClientVersion cvCanary =
      makeCv(2, 1525, "15.25", 4, 4, ItemDataSource::Protobuf);

  ChunkedMap map;
  map.createNew(64, 64, 792, toRawOtbmVersion(OtbmVersion::V3), 2, 7, "Pre800");
  map.setFormatProfile(resolveDefaultMapFormatProfile(cv792));
  Tile *t = putGround(map, store, {10, 10, 7});

  auto high_chg = std::make_unique<Item>(202);
  high_chg->setType(store.getItemTypeByServerId(202));
  high_chg->setCharges(500);
  t->addItemDirect(std::move(high_chg));

  auto low_chg = std::make_unique<Item>(202);
  low_chg->setType(store.getItemTypeByServerId(202));
  low_chg->setCharges(12);
  t->addItemDirect(std::move(low_chg));

  auto pod = std::make_unique<Item>(203);
  pod->setType(store.getItemTypeByServerId(203));
  pod->setPodiumData(PodiumData{.direction = 0u, .look_type = 128u});
  pod->setTier(2u);
  t->addItemDirect(std::move(pod));

  MapSavingService saver(nullptr, nullptr, &codecs);
  const fs::path p_mut = root / "tfs792_mut.otbm";
  const auto r_mut = saver.save(p_mut, map, nullptr, &cv792);
  require(r_mut.success && r_mut.diagnostics.omitted_incompatible_item_attrs >= 3u,
          "TFS 7.92 mutable save must omit u16 Charges (500), Podium (40), and Tier (41)");

  const fs::path p_const = root / "tfs792_const.otbm";
  const ChunkedMap &const_map = map;
  const auto r_const = saver.save(p_const, const_map, nullptr, &cv792);
  require(r_const.success &&
              r_const.diagnostics.omitted_incompatible_item_attrs >= 3u,
          "TFS 7.92 const save must thread ClientVersion identically");

  for (const fs::path &p : {p_mut, p_const}) {
    const auto rd = OtbmReader::read(p, &store);
    require(rd.success && rd.map != nullptr, "Failed reading saved TFS 7.92 map");
    const Tile *lt = rd.map->getTile({10, 10, 7});
    require(lt && lt->getItemCount() == 3u, "Expected 3 items on TFS 7.92 tile");
    require(lt->getItem(0)->getCharges() == 0u,
            "TFS < 800 must omit >255 charges when supports_charges_u16=false");
    require(lt->getItem(1)->getSubtype() == 12u,
            "TFS < 800 must preserve <=255 charges via OTBM_ATTR_RUNE_CHARGES (12)");
    require(!lt->getItem(2)->hasPodiumOutfit() && lt->getItem(2)->getTier() == 0u,
            "TFS < 800 must omit Podium (40) and Tier (41)");
  }

  // Cross-family guard: Canary 15.25 client passed to TFS 8.60 save() must be ignored
  ChunkedMap tfs860;
  tfs860.createNew(64, 64, 860, toRawOtbmVersion(OtbmVersion::V3), 3, 20, "Tfs860Guard");
  Tile *t86 = putGround(tfs860, store, {8, 8, 7});
  auto p86 = std::make_unique<Item>(203);
  p86->setType(store.getItemTypeByServerId(203));
  p86->setPodiumData(PodiumData{.direction = 0u, .look_type = 128u});
  p86->setTier(3u);
  t86->addItemDirect(std::move(p86));

  const fs::path p_guard = root / "tfs860_cross_guard.otbm";
  const auto r_guard = saver.save(p_guard, tfs860, nullptr, &cvCanary);
  require(r_guard.success &&
              r_guard.diagnostics.omitted_incompatible_item_attrs >= 2u,
          "Cross-family Canary ClientVersion must NOT unlock 40/41 on TFS 8.60 save()");
  const auto rd_guard = OtbmReader::read(p_guard, &store);
  require(rd_guard.success && rd_guard.map &&
              !rd_guard.map->getTile({8, 8, 7})->getItem(0)->hasPodiumOutfit() &&
              rd_guard.map->getTile({8, 8, 7})->getItem(0)->getTier() == 0u,
          "Reloaded TFS 8.60 map must contain neither Podium (40) nor Tier (41)");
}

// 2) TFS 8.60 (3.20, no 40/41), TFS 10.98 (3.57, 40/41), and TFS-ZONES (0x0040 u16[])
void testTfsFamilyMatrixEndToEnd(const fs::path &root,
                                 const ItemDefinitionStore &store) {
  const auto codecs = ZoneCodecRegistry::createDefault();
  const ClientVersion cv860 = makeCv(1, 860, "8.60", 20, 3, ItemDataSource::OTB);
  const ClientVersion cv1098 = makeCv(2, 1098, "10.98", 57, 3, ItemDataSource::OTB);
  MapSavingService saver(nullptr, nullptr, &codecs);

  // 2A) TFS 8.60 (3.20)
  {
    ChunkedMap m;
    m.createNew(64, 64, 860, toRawOtbmVersion(OtbmVersion::V3), 3, 20, "Tfs860");
    m.setFormatProfile(resolveDefaultMapFormatProfile(cv860));
    m.addHouse(std::make_unique<House>(1));
    m.addHouse(std::make_unique<House>(2)); // 0-tile -> omitted (P0-09)
    Tile *t = putGround(m, store, {10, 10, 7});
    t->setHouseId(1);
    m.addHouseTile(1, {10, 10, 7});
    auto r = std::make_unique<Item>(202);
    r->setType(store.getItemTypeByServerId(202));
    r->setCharges(500);
    t->addItemDirect(std::move(r));
    auto p = std::make_unique<Item>(203);
    p->setType(store.getItemTypeByServerId(203));
    p->setPodiumData(PodiumData{.direction = 0u, .look_type = 128u});
    p->setTier(2u);
    t->addItemDirect(std::move(p));
    t->setSpawn(std::make_unique<Spawn>(Position{10, 10, 7}, 2));
    t->setCreature(std::make_unique<Creature>("Orc", 4, 0, false));

    const fs::path out = root / "matrix_tfs860.otbm";
    const auto sres = saver.save(out, m, nullptr, &cv860);
    require(sres.success && sres.omitted_zero_tile_houses == 1u &&
                sres.diagnostics.omitted_incompatible_item_attrs >= 2u,
            "TFS 8.60 matrix save failed: " + sres.error);
    require(!hasGzipMagic(out) && fs::exists(root / "matrix_tfs860-spawn.xml") &&
                fs::exists(root / "matrix_tfs860-house.xml") &&
                !fs::exists(root / "matrix_tfs860-npc.xml") &&
                !fs::exists(root / "matrix_tfs860-zones.xml"),
            "TFS 8.60 sidecar layout mismatch");
    require(readTextFile(root / "matrix_tfs860-spawn.xml").find("spawntime=\"10\"") !=
                std::string::npos,
            "TFS 8.60 must clamp spawntime 4 -> 10 (P0-11)");

    const auto rd = OtbmReader::read(out, &store);
    require(rd.success && rd.map != nullptr, "TFS 8.60 reload failed");
    const Tile *lt = rd.map->getTile({10, 10, 7});
    require(lt && lt->getItem(0)->getCharges() == 500u &&
                !lt->getItem(1)->hasPodiumOutfit() && lt->getItem(1)->getTier() == 0u,
            "TFS 8.60 item attr matrix mismatch");
    FormatDetectionInput det_in;
    det_in.otbm_path = out;
    det_in.header = OtbmReader::readHeader(out);
    det_in.client_data_source = ItemDataSource::OTB;
    const auto det = MapFormatDetector::detect(det_in, codecs);
    require(det.server_family == ServerFamily::Tfs && !det.compress_gzip &&
                !det.use_attribute_map && det.spawn_mode == SpawnStorageMode::Unified &&
                det.zone_system_id.empty(),
            "TFS 8.60 MapFormatDetector mismatch");
  }

  // 2B) TFS 10.98 (3.57)
  {
    ChunkedMap m;
    m.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57, "Tfs1098");
    m.setFormatProfile(resolveDefaultMapFormatProfile(cv1098));
    Tile *t = putGround(m, store, {12, 12, 7});
    auto p = std::make_unique<Item>(203);
    p->setType(store.getItemTypeByServerId(203));
    p->setPodiumData(PodiumData{.direction = 0u, .look_type = 136u});
    p->setTier(5u);
    p->setGenericAttribute("canary_only", std::string("drop-on-tfs"));
    t->addItemDirect(std::move(p));

    const fs::path out = root / "matrix_tfs1098.otbm";
    const auto sres = saver.save(out, m, nullptr, &cv1098);
    require(sres.success && sres.diagnostics.emitted_empty_waypoints == 1u &&
                sres.diagnostics.omitted_incompatible_item_attrs >= 1u,
            "TFS 10.98 save failed: " + sres.error);
    const auto rd = OtbmReader::read(out, &store);
    require(rd.success && rd.map != nullptr, "TFS 10.98 reload failed");
    const Item *lp = rd.map->getTile({12, 12, 7})->getItem(0);
    require(lp && lp->getPodiumData() != nullptr &&
                lp->getPodiumData()->look_type == 136u &&
                lp->getPodiumData()->direction == 0u && lp->getTier() == 5u &&
                lp->getGenericAttributes().empty(),
            "TFS 10.98 must preserve attr 40/41 and omit attr 128");
  }

  // 2C) TFS-ZONES (0x0040 trailing u16[])
  {
    ChunkedMap m;
    m.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57, "TfsZones");
    MapFormatProfile prof = resolveDefaultMapFormatProfile(cv1098);
    prof.zone_system_id = std::string(ZoneSystems::kTfs);
    m.setFormatProfile(prof);
    auto tz = std::make_unique<TfsZoneStore>();
    tz->addZoneId({14, 14, 7}, 3u);
    tz->addZoneId({14, 14, 7}, 42u);
    m.setZoneStore(std::move(tz));
    putGround(m, store, {14, 14, 7});

    const fs::path out = root / "matrix_tfs_zones.otbm";
    const auto sres = saver.save(out, m, nullptr, &cv1098);
    require(sres.success && !fs::exists(root / "matrix_tfs_zones-zones.xml"),
            "TFS-ZONES save failed or unexpectedly wrote -zones.xml");
    const auto rd = OtbmReader::read(out, &store);
    require(rd.success && rd.saw_tfs_tile_zones && rd.map->getTfsZoneStore() &&
                rd.map->getTfsZoneStore()->getZoneIds({14, 14, 7}) ==
                    (std::vector<uint16_t>{3u, 42u}),
            "TFS-ZONES 0x0040 u16[] round-trip mismatch");
    FormatDetectionInput det_in;
    det_in.otbm_path = out;
    det_in.header = OtbmReader::readHeader(out);
    det_in.header.saw_tfs_tile_zones = rd.saw_tfs_tile_zones;
    det_in.client_data_source = ItemDataSource::OTB;
    const auto det = MapFormatDetector::detect(det_in, codecs);
    require(det.server_family == ServerFamily::Tfs &&
                det.zone_system_id == ZoneSystems::kTfs,
            "TFS-ZONES MapFormatDetector mismatch");
  }
}

// 3) Canary (use_attribute_map=true, uncompressed, V3/V5/V6) & Crystal (strict 9-attr, GZIP 1F 8B)
void testCanaryAndCrystalEndToEnd(const fs::path &root,
                                  const ItemDefinitionStore &canary_store) {
  const auto codecs = ZoneCodecRegistry::createDefault();
  const ClientVersion cvCanary =
      makeCv(3, 1525, "15.25", 4, 4, ItemDataSource::Protobuf);
  const ClientVersion cvCrystal =
      makeCv(4, 1530, "15.30", 4, 4, ItemDataSource::Protobuf);
  MapSavingService saver(nullptr, nullptr, &codecs);

  for (OtbmVersion ver : {OtbmVersion::V3, OtbmVersion::V5, OtbmVersion::V6}) {
    ChunkedMap m;
    m.createNew(64, 64, 1525, toRawOtbmVersion(ver), 4, 4, "CanaryFull");
    MapFormatProfile prof = resolveDefaultMapFormatProfile(cvCanary);
    prof.otbm_version = ver;
    prof.compress_gzip = false;
    prof.use_attribute_map = true;
    m.setFormatProfile(prof);

    auto cz = std::make_unique<CanaryZoneStore>();
    cz->addZone(1u, "boss.arena");
    cz->addZoneId({10, 10, 7}, 1u);
    m.setZoneStore(std::move(cz));

    Tile *t = putGround(m, canary_store, {10, 10, 7}, 3100u);
    auto pod = std::make_unique<Item>(3203);
    pod->setType(canary_store.getItemTypeByServerId(3203));
    pod->setDescription("Canary Podium Desc");
    pod->setTier(4u);
    pod->setPodiumData(PodiumData{
        .direction = 2u, .show_platform = true, .show_outfit = true,
        .look_type = 0u, .look_type_ex = 35105u});
    pod->setGenericAttribute("quest_flag", std::string("unlocked"));
    t->addItemDirect(std::move(pod));
    t->addItemDirect(std::make_unique<Item>(70000u));

    t->setSpawn(std::make_unique<Spawn>(Position{10, 10, 7}, 3,
                                        SpawnKind::Monster | SpawnKind::Npc));
    auto mon = std::make_unique<Creature>("Rat", 2, 0, false);
    mon->weight = 0u;
    t->setCreature(std::move(mon));
    putGround(m, canary_store, {11, 10, 7}, 3100u)
        ->setCreature(std::make_unique<Creature>("CanaryNpc", 5, 0, true));

    const std::string stem =
        "matrix_canary_v" + std::to_string(toDisplayOtbmVersion(ver));
    const fs::path out = root / (stem + ".otbm");
    const auto sres = saver.save(out, m, nullptr, &cvCanary);
    require(sres.success && !hasGzipMagic(out),
            "Canary save failed or unexpectedly compressed: " + sres.error);
    require(fs::exists(root / (stem + "-monster.xml")) &&
                fs::exists(root / (stem + "-npc.xml")) &&
                fs::exists(root / (stem + "-zones.xml")),
            "Canary split spawns & zones sidecars missing");

    const auto rd = OtbmReader::read(out, &canary_store);
    require(rd.success && rd.map != nullptr && rd.saw_attribute_map &&
                rd.saw_canary_tile_zones &&
                rd.version.raw_version == toRawOtbmVersion(ver),
            "Canary OTBM reload failed for V" +
                std::to_string(toDisplayOtbmVersion(ver)));
    const Tile *lt = rd.map->getTile({10, 10, 7});
    const Item *lpod = lt->getItem(0);
    require(lt->getItemCount() == 2u &&
                lpod->getDescription() == "Canary Podium Desc" &&
                lpod->getTier() == 4u && lpod->getPodiumData() != nullptr &&
                lpod->getPodiumData()->direction == 2u &&
                lpod->getPodiumData()->look_type_ex == 35105u &&
                lpod->hasGenericAttribute("quest_flag") &&
                lt->getItem(1)->getServerId() == 70000u,
            "Canary AttributeMap (128) round-trip mismatch");

    const std::string mon_xml = readTextFile(root / (stem + "-monster.xml"));
    require(mon_xml.find("spawntime=\"2\"") != std::string::npos &&
                mon_xml.find("weight=\"0\"") != std::string::npos,
            "Canary split spawn must preserve spawntime=2 and weight=0");

    FormatDetectionInput det_in;
    det_in.otbm_path = out;
    det_in.header = OtbmReader::readHeader(out);
    det_in.header.saw_canary_tile_zones = rd.saw_canary_tile_zones;
    det_in.saw_attribute_map_128 = rd.saw_attribute_map;
    det_in.has_attribute_map_scan = true;
    det_in.client_data_source = ItemDataSource::Protobuf;
    const auto det = MapFormatDetector::detect(det_in, codecs);
    require(det.server_family == ServerFamily::Canary &&
                det.otbm_version == ver && !det.compress_gzip &&
                det.use_attribute_map &&
                det.spawn_mode == SpawnStorageMode::SplitMonsterNpc &&
                det.zone_system_id == ZoneSystems::kCanary,
            "Canary MapFormatDetector mismatch");
  }

  // 3B) Crystal (use_attribute_map=false, GZIP 1F 8B, strict 9-attr allowlist)
  {
    ChunkedMap m;
    m.createNew(64, 64, 1530, toRawOtbmVersion(OtbmVersion::V5), 4, 4, "CrystalStrict");
    MapFormatProfile prof = resolveDefaultMapFormatProfile(cvCrystal);
    prof.compress_gzip = true;
    prof.use_attribute_map = false;
    m.setFormatProfile(prof);

    auto cz = std::make_unique<CanaryZoneStore>();
    cz->addZone(1u, "boss.brain-head");
    cz->addZoneId({10, 10, 7}, 1u);
    m.setZoneStore(std::move(cz));

    Tile *t = putGround(m, canary_store, {10, 10, 7}, 3100u);
    auto it = std::make_unique<Item>(3203);
    it->setType(canary_store.getItemTypeByServerId(3203));
    it->setActionId(1234);
    it->setDescription("Native Desc 7");
    it->setCharges(300);
    it->setDuration(50000);
    it->setTier(3);
    it->setPodiumData(PodiumData{.direction = 2u, .look_type = 128u});
    it->setGenericAttribute("custom_drop", std::string("x"));
    t->addItemDirect(std::move(it));
    t->setSpawn(std::make_unique<Spawn>(Position{10, 10, 7}, 2, SpawnKind::Monster));
    t->setCreature(std::make_unique<Creature>("Orc", 1, 0, false));

    const fs::path out = root / "matrix_crystal_gzip.otbm";
    const auto sres = saver.save(out, m, nullptr, &cvCrystal);
    require(sres.success && hasGzipMagic(out) &&
                sres.diagnostics.omitted_incompatible_item_attrs >= 4u,
            "Crystal GZIP save failed or did not enforce strict 9-attr allowlist");
    require(fs::exists(root / "matrix_crystal_gzip-monster.xml") &&
                fs::exists(root / "matrix_crystal_gzip-npc.xml") &&
                fs::exists(root / "matrix_crystal_gzip-zones.xml"),
            "Crystal sidecars missing");

    const auto rd = OtbmReader::read(out, &canary_store);
    require(rd.success && rd.map != nullptr && rd.is_compressed &&
                !rd.saw_attribute_map && rd.saw_canary_tile_zones,
            "Crystal GZIP reload failed or leaked AttributeMap (128)");
    const Item *li = rd.map->getTile({10, 10, 7})->getItem(0);
    require(li->getActionId() == 1234u && li->getDescription() == "Native Desc 7" &&
                li->getCharges() == 300u && li->getDuration() == 0u &&
                li->getTier() == 0u && !li->hasPodiumOutfit() &&
                li->getGenericAttributes().empty(),
            "Crystal strict 9-attr allowlist round-trip mismatch");

    FormatDetectionInput det_in;
    det_in.otbm_path = out;
    det_in.header = OtbmReader::readHeader(out);
    det_in.header.saw_canary_tile_zones = rd.saw_canary_tile_zones;
    det_in.saw_attribute_map_128 = rd.saw_attribute_map;
    det_in.has_attribute_map_scan = true;
    det_in.client_data_source = ItemDataSource::Protobuf;
    const auto det = MapFormatDetector::detect(det_in, codecs);
    require(det.server_family == ServerFamily::Canary && det.compress_gzip &&
                !det.use_attribute_map &&
                det.spawn_mode == SpawnStorageMode::SplitMonsterNpc &&
                det.zone_system_id == ZoneSystems::kCanary,
            "Crystal MapFormatDetector must detect Canary + GZIP + use_attribute_map=false");
  }
}

// 4) SRV (V1, FluidMapping::Srv)
void testSrvV1EndToEnd(const fs::path &root, const ItemDefinitionStore &store) {
  const auto codecs = ZoneCodecRegistry::createDefault();
  const ClientVersion cvSrv = makeCv(5, 770, "7.70-srv", 3, 1, ItemDataSource::SRV);

  ChunkedMap m;
  m.createNew(64, 64, 770, toRawOtbmVersion(OtbmVersion::V1), 1, 3, "SrvV1");
  MapFormatProfile prof = resolveDefaultMapFormatProfile(cvSrv);
  prof.otbm_version = OtbmVersion::V1;
  m.setFormatProfile(prof);
  auto mv = m.getVersion();
  mv.otbm_version = toRawOtbmVersion(OtbmVersion::V1);
  mv.items_major_version = 1u;
  mv.items_minor_version = 3u;
  m.setVersion(mv);

  Tile *t = putGround(m, store, {8, 8, 7});
  auto gold = std::make_unique<Item>(201, 50);
  gold->setType(store.getItemTypeByServerId(201));
  t->addItemDirect(std::move(gold));
  auto wine = std::make_unique<Item>(2006, SequentialFluids::kWine);
  wine->setType(store.getItemTypeByServerId(2006));
  t->addItemDirect(std::move(wine));
  auto rune_ok = std::make_unique<Item>(202);
  rune_ok->setType(store.getItemTypeByServerId(202));
  rune_ok->setCharges(10);
  t->addItemDirect(std::move(rune_ok));
  auto rune_big = std::make_unique<Item>(202);
  rune_big->setType(store.getItemTypeByServerId(202));
  rune_big->setCharges(300);
  t->addItemDirect(std::move(rune_big));

  MapParityValidator validator;
  const ParityScanReport &rep = validator.scan(m, &store, 1u, &cvSrv);
  require(rep.error_count == 0u && rep.warning_count == 1u &&
              rep.issues[0].rule == ParityRuleId::OtbmV1Deprecated,
          "SRV V1 must emit only OtbmV1Deprecated Warning and 0 Errors");

  MapSavingService saver(nullptr, nullptr, &codecs);
  const fs::path out = root / "matrix_srv_v1.otbm";
  const auto sres = saver.save(out, m, nullptr, &cvSrv);
  require(sres.success && sres.diagnostics.warnings_v1_inline_count == 0u &&
              sres.diagnostics.omitted_incompatible_item_attrs >= 1u,
          "SRV V1 save failed or warned on V1 inline count");

  OtbmReadOptions ropts;
  ropts.client_data = &store;
  ropts.rules = resolveFormatRules(prof, &cvSrv, 1u, 3u);
  const auto rd = OtbmReader::read(out, ropts);
  require(rd.success && rd.map &&
              rd.version.otbm_version == toRawOtbmVersion(OtbmVersion::V1),
          "SRV V1 reload failed");
  const Tile *lt = rd.map->getTile({8, 8, 7});
  require(lt && lt->getItemCount() == 4u && lt->getItem(0)->getCount() == 50u &&
              lt->getItem(1)->getSubtype() == SequentialFluids::kWine &&
              serverFluidToSpritePattern(lt->getItem(1)->getSubtype(),
                                         FluidMapping::Srv) == 7u &&
              lt->getItem(2)->getSubtype() == 10u &&
              lt->getItem(3)->getCharges() == 0u,
          "SRV V1 inline count / fluid / RuneCharges round-trip mismatch");
}

} // namespace

int main() {
  try {
    TestHarness::ScopedTempDir tmp("tme_server_parity_matrix");
    const ItemDefinitionStore tfs_store = makeMatrixStore();
    const ItemDefinitionStore canary_store = makeCanaryIdStore();

    testTfsPre800AndCrossFamilyClientGuard(tmp.path, tfs_store);
    testTfsFamilyMatrixEndToEnd(tmp.path, tfs_store);
    testCanaryAndCrystalEndToEnd(tmp.path, canary_store);
    testSrvV1EndToEnd(tmp.path, tfs_store);
    ServerParityMatrixExtra::testDeletedTileBoundMonstersCleanup(tmp.path, tfs_store);
    ServerParityMatrixExtra::testCrossFamilyConvertedCopyBidirectional(
        tmp.path, tfs_store, canary_store);
    ServerParityMatrixExtra::testP204ItemTypeIsContainer(tmp.path);
    ServerParityMatrixExtra::testMapFormatOptionsUnlockOnIdSpaceChanged();

    RealServerSmokeCases::runIfEnvSet();

    std::cout << "ServerParityMatrixTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "ServerParityMatrixTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
