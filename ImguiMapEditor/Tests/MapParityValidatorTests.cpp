#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Services/Map/MapParityValidator.h"
#include "Tests/TestEntry.h"

#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::Services;

void require(bool cond, const std::string &msg) {
  if (!cond) throw std::runtime_error(msg);
}

size_t countRule(const ParityScanReport &report, ParityRuleId rule,
                 std::optional<ParitySeverity> sev = std::nullopt) {
  size_t n = 0;
  for (const auto &issue : report.issues) {
    if (issue.rule == rule && (!sev.has_value() || issue.severity == *sev)) ++n;
  }
  return n;
}

Tile *placeGround(ChunkedMap &map, const ItemDefinitionStore &cat, Position pos,
                  uint32_t ground_id = 100u) {
  Tile *t = map.getOrCreateTile(pos);
  t->emplaceGround(ground_id, cat.getItemTypeByServerId(ground_id));
  return t;
}

ItemDefinitionStore buildTestCatalog() {
  ItemDefinitionStore store;
  std::vector<ItemType> items;
  auto add = [&](uint32_t sid, uint32_t cid, ItemGroup grp,
                 ItemFlag flags = ItemFlag::None,
                 ItemTypeEnum itype = ItemTypeEnum::None,
                 uint16_t deequip = 0, uint32_t decay_dur = 0,
                 uint16_t decay_to = 0) {
    ItemType t;
    t.server_id = sid; t.client_id = cid; t.group = grp;
    t.flags = flags; t.item_type = itype; t.transform_de_equip_to = deequip;
    t.decayDuration = decay_dur; t.decayTo = decay_to;
    items.push_back(std::move(t));
  };
  add(100, 100, ItemGroup::Ground);
  add(101, 101, ItemGroup::Ground);
  add(200, 200, ItemGroup::None, ItemFlag::Moveable);
  add(201, 201, ItemGroup::None, ItemFlag::Unpassable);
  add(202, 202, ItemGroup::None, ItemFlag::None, ItemTypeEnum::Bed);
  add(203, 203, ItemGroup::None, ItemFlag::None, ItemTypeEnum::TrashHolder);
  add(204, 204, ItemGroup::Deprecated);
  add(205, 205, ItemGroup::Container, ItemFlag::None, ItemTypeEnum::Container);
  add(206, 206, ItemGroup::None, ItemFlag::None, ItemTypeEnum::Podium);
  add(207, 207, ItemGroup::None, ItemFlag::None, ItemTypeEnum::None, 208, 60, 208);
  add(208, 0, ItemGroup::None);
  add(209, 209, ItemGroup::Fluid);
  add(210, 210, ItemGroup::Splash);
  add(211, 211, ItemGroup::None, ItemFlag::None, ItemTypeEnum::None, 208, 0, 0);
  add(300, 500, ItemGroup::None);
  add(301, 500, ItemGroup::None);
  add(70000, 70000, ItemGroup::None);
  store.setItems(std::move(items));
  return store;
}

ClientVersion makeClient(uint32_t id, uint32_t ver, const char *name,
                         uint32_t otb_minor, uint32_t otb_major,
                         ItemDataSource src) {
  ClientVersion cv(id, ver, name, otb_minor);
  cv.setDataSource(src);
  cv.setOtbMajor(otb_major);
  return cv;
}

void testIncrementalChunkCacheAndPurge() {
  const ItemDefinitionStore catalog = buildTestCatalog();
  const ClientVersion tfs_cv = makeClient(1, 1098, "10.98", 57, 3, ItemDataSource::OTB);
  const ClientVersion canary_cv = makeClient(3, 1525, "15.25", 4, 4, ItemDataSource::Protobuf);

  ChunkedMap map;
  map.createNew(512, 512, 1098);
  MapFormatProfile prof = resolveDefaultMapFormatProfile(tfs_cv);
  map.setFormatProfile(prof);

  for (int cy = 0; cy < 4; ++cy)
    for (int cx = 0; cx < 4; ++cx)
      placeGround(map, catalog, Position{cx * 32 + 2, cy * 32 + 2, 7});

  MapParityValidator validator;
  const ParityScanReport &r1 = validator.scan(map, &catalog, 1u, &tfs_cv);
  require(r1.stats.chunks_total == 16u && r1.stats.chunks_rescanned == 16u &&
              r1.stats.chunks_reused == 0u && r1.empty(),
          "Cold scan must scan all 16 clean chunks");

  const ParityScanReport &r2 = validator.scan(map, &catalog, 1u, &tfs_cv);
  require(r2.stats.chunks_rescanned == 0u && r2.stats.chunks_reused == 16u &&
              r2.stats.scan_time_ms < 50.0,
          "Unchanged rescan must hit 100% chunk cache");

  // Mutate 1 tile in 1 chunk -> only 1 chunk rescanned
  auto dep = std::make_unique<Item>(204);
  dep->setType(catalog.getItemTypeByServerId(204));
  map.getTile({2 * 32 + 2, 1 * 32 + 2, 7})->addItemDirect(std::move(dep));
  const ParityScanReport &r3 = validator.scan(map, &catalog, 1u, &tfs_cv);
  require(r3.stats.chunks_rescanned == 1u && r3.stats.chunks_reused == 15u &&
              countRule(r3, ParityRuleId::DeprecatedItem, ParitySeverity::Error) == 1u,
          "Single-tile edit must rescan only the modified chunk");

  // Remove last tile in chunk (3, 3) -> purged from cache
  (void)map.removeTile({3 * 32 + 2, 3 * 32 + 2, 7});
  const ParityScanReport &r4 = validator.scan(map, &catalog, 1u, &tfs_cv);
  require(r4.stats.chunks_total == 15u && r4.stats.chunks_purged == 1u &&
              r4.stats.chunks_reused == 15u && r4.stats.chunks_rescanned == 0u,
          "Emptied chunk must be purged from cache");

  // Catalog epoch bump & format profile change invalidate full cache
  const ParityScanReport &r5 = validator.scan(map, &catalog, 2u, &tfs_cv);
  require(r5.stats.chunks_rescanned == 15u && r5.stats.chunks_reused == 0u,
          "Catalog epoch bump must invalidate chunk cache");

  prof.server_family = ServerFamily::Canary;
  map.setFormatProfile(prof);
  const ParityScanReport &r6 = validator.scan(map, &catalog, 2u, &canary_cv);
  require(r6.stats.chunks_rescanned == 15u && r6.stats.chunks_reused == 0u,
          "Format rules hash change must invalidate chunk cache");
}

void testCanaryParityRules() {
  const ItemDefinitionStore catalog = buildTestCatalog();
  const ClientVersion canary_cv = makeClient(3, 1525, "15.25", 4, 4, ItemDataSource::Protobuf);
  MapParityValidator validator;

  // Canary strict 9-attr rules
  {
    ChunkedMap map;
    map.createNew(64, 64, 1525);
    MapFormatProfile prof = resolveDefaultMapFormatProfile(canary_cv);
    prof.otbm_version = OtbmVersion::V1;
    map.setFormatProfile(prof);
    auto ver = map.getVersion();
    ver.items_major_version = 0; ver.items_minor_version = 0;
    map.setVersion(ver);

    // P0-03/P0-05: serverId>65535, desc, podium, tier, duration, opaque
    Tile *t1 = placeGround(map, catalog, {5, 5, 7});
    auto it = std::make_unique<Item>(70000);
    it->setDescription("Custom desc");
    it->setTier(3);
    it->setDuration(5000);
    PodiumData pod;
    pod.look_type = 128;
    it->setPodiumData(pod);
    it->addOpaqueAttribute(OpaqueTileAttribute{.attributeId = 99, .rawBytes = {1, 2}});
    t1->addItemDirect(std::move(it));

    // P0-14: Canary house drops movable + bed + trashholder, keeps wall
    auto house = std::make_unique<House>(1);
    house->name = "Canary Villa";
    map.addHouse(std::move(house));
    Tile *ht = placeGround(map, catalog, {6, 5, 7});
    ht->setHouseId(1);
    for (uint32_t sid : {200u, 202u, 203u, 201u}) {
      ht->addItemDirect(std::make_unique<Item>(sid));
    }

    // P1-28/P1-13: transformDeEquipTo with matching decay (207) vs without decay (211) & clientId == 0
    Tile *t2 = placeGround(map, catalog, {7, 5, 7});
    t2->addItemDirect(std::make_unique<Item>(207));
    t2->addItemDirect(std::make_unique<Item>(208));
    t2->addItemDirect(std::make_unique<Item>(211));

    // P1-29 & P1-12: flag-only tile + reserved "Default" zone + undefined zone ID 99
    map.getOrCreateTile({8, 5, 7})->addFlag(TileFlag::ProtectionZone);
    auto cz = std::make_unique<CanaryZoneStore>();
    cz->setDefinitions({{1, "Default"}, {2, "ValidZone"}});
    cz->addZoneId({9, 5, 7}, 99);
    map.setZoneStore(std::move(cz));

    // P2-10: >= 8192 byte string, raw 0xFD byte, empty town name & (0,0,0) temple
    Tile *ts = placeGround(map, catalog, {10, 5, 7});
    auto book = std::make_unique<Item>(201);
    book->setText(std::string(8192, 'a'));
    ts->addItemDirect(std::move(book));
    auto sign = std::make_unique<Item>(201);
    std::string raw_bad = "hi";
    raw_bad.push_back(static_cast<char>(0xFD));
    sign->setText(raw_bad);
    ts->addItemDirect(std::move(sign));
    map.addTown(1, "", Position{0, 0, 0});

    // P2-08: 1 empty spawn + 1 populated spawn
    placeGround(map, catalog, {20, 20, 7})->setSpawn(std::make_unique<Spawn>(Position{20, 20, 7}, 2));
    placeGround(map, catalog, {40, 40, 7})->setSpawn(std::make_unique<Spawn>(Position{40, 40, 7}, 2));
    placeGround(map, catalog, {41, 40, 7})->setCreature(std::make_unique<Creature>("Rat", 1, 2, false));

    const ParityScanReport &rep = validator.scan(map, &catalog, 1u, &canary_cv);
    require(countRule(rep, ParityRuleId::InvalidHeaderItemsVersion, ParitySeverity::Error) == 1u, "P0-17 failed");
    require(countRule(rep, ParityRuleId::OtbmV1Deprecated, ParitySeverity::Warning) == 1u, "P1-06 failed");
    require(countRule(rep, ParityRuleId::IncompatibleItemAttributes, ParitySeverity::Error) == 1u &&
                countRule(rep, ParityRuleId::IncompatibleItemAttributes) >= 6u,
            "P0-03/P0-05 failed");
    require(countRule(rep, ParityRuleId::SpawnTimeBelowMinimum, ParitySeverity::Error) == 1u,
            "P1-10: Canary spawntime=1s must fail global minimum 10s");
    require(countRule(rep, ParityRuleId::HouseTileDroppedItem, ParitySeverity::Warning) == 3u, "P0-14 Canary failed");
    require(countRule(rep, ParityRuleId::DeEquipTransformItem, ParitySeverity::Warning) == 1u,
            "P1-13: Canary must warn on decaying transformDeEquipTo (207) and skip non-decaying (211)");
    require(countRule(rep, ParityRuleId::ZeroClientIdItem, ParitySeverity::Warning) == 1u, "P1-28 clientId=0 failed");
    require(countRule(rep, ParityRuleId::FlagOnlyTile, ParitySeverity::Warning) == 2u, "P1-29 failed");
    require(countRule(rep, ParityRuleId::InvalidZoneConfiguration, ParitySeverity::Error) == 1u &&
                countRule(rep, ParityRuleId::InvalidZoneConfiguration, ParitySeverity::Warning) >= 1u,
            "P1-12 Canary zone rules failed");
    require(countRule(rep, ParityRuleId::OversizedString, ParitySeverity::Error) == 1u &&
                countRule(rep, ParityRuleId::UnsafeStringBytes, ParitySeverity::Error) == 1u &&
                countRule(rep, ParityRuleId::InvalidTownMetadata, ParitySeverity::Warning) == 2u,
            "P2-10 string/town rules failed");
    require(countRule(rep, ParityRuleId::EmptySpawnRegion, ParitySeverity::Info) == 1u, "P2-08 failed");
  }
}

void testTfsParityRules() {
  const ItemDefinitionStore catalog = buildTestCatalog();
  const ClientVersion tfs860 = makeClient(2, 860, "8.60", 20, 3, ItemDataSource::OTB);
  const ClientVersion tfs1098 = makeClient(1, 1098, "10.98", 57, 3, ItemDataSource::OTB);

  ChunkedMap map;
  map.createNew(64, 64, 860);
  MapFormatProfile prof = resolveDefaultMapFormatProfile(tfs860);
  prof.compress_gzip = true;
  map.setFormatProfile(prof);

  auto h = std::make_unique<House>(1);
  h->name = "TFS House";
  map.addHouse(std::move(h));
  Tile *ht = placeGround(map, catalog, {2, 2, 7});
  ht->setHouseId(1);
  for (uint32_t sid : {200u, 202u, 203u}) {
    ht->addItemDirect(std::make_unique<Item>(sid));
  }

  // P0-18: 1 ground + 9 items + 1 creature = 11 > 10
  Tile *ov = placeGround(map, catalog, {3, 2, 7});
  for (int i = 0; i < 9; ++i) ov->addItemDirect(std::make_unique<Item>(201));
  ov->setCreature(std::make_unique<Creature>("Orc", 15, 2, false));

  // P1-04: unknown ID + duplicate ground in items_
  Tile *inv = placeGround(map, catalog, {4, 2, 7});
  inv->addItemDirect(std::make_unique<Item>(9999));
  inv->addItemDirect(std::make_unique<Item>(101));

  // P0-03: podium + tier (< 1097 vs >= 1097)
  Tile *pod_t = placeGround(map, catalog, {5, 2, 7});
  auto pitem = std::make_unique<Item>(206);
  PodiumData pod;
  pod.look_type = 128;
  pitem->setPodiumData(pod);
  pitem->setTier(1);
  pod_t->addItemDirect(std::move(pitem));

  // P1-12: inactive TFS zone tiles (zone store populated, then zone system cleared in profile)
  auto tz = std::make_unique<TfsZoneStore>();
  tz->addZoneId({2, 2, 7}, 5);
  map.setZoneStore(std::move(tz));
  map.setFormatProfile(prof);

  MapParityValidator validator;
  const ParityScanReport &rep860 = validator.scan(map, &catalog, 1u, &tfs860);
  require(countRule(rep860, ParityRuleId::GzipUnsupportedOnTfs, ParitySeverity::Error) == 1u, "P1-09 failed");
  require(countRule(rep860, ParityRuleId::HouseTileDroppedItem) == 1u, "P0-14 TFS failed");
  require(countRule(rep860, ParityRuleId::TileStackOverflow, ParitySeverity::Warning) == 1u, "P0-18 failed");
  require(countRule(rep860, ParityRuleId::InvalidItemId, ParitySeverity::Error) == 1u &&
              countRule(rep860, ParityRuleId::DuplicateGroundItem, ParitySeverity::Warning) == 1u,
          "P1-04 failed");
  require(countRule(rep860, ParityRuleId::IncompatibleItemAttributes) == 2u, "TFS 8.60 podium/tier failed");
  require(countRule(rep860, ParityRuleId::InvalidZoneConfiguration, ParitySeverity::Warning) == 1u,
          "P1-12 TFS inactive zone failed");

  const ParityScanReport &rep1098 = validator.scan(map, &catalog, 1u, &tfs1098);
  require(countRule(rep1098, ParityRuleId::IncompatibleItemAttributes,
                    ParitySeverity::Error) == 0u &&
              countRule(rep1098, ParityRuleId::IncompatibleItemAttributes,
                        ParitySeverity::Warning) == 2u &&
              countRule(rep1098, ParityRuleId::IncompatibleItemAttributes,
                        ParitySeverity::Info) == 0u,
          "P1-05: TFS 10.98 must emit Warning (not Info) for attr 40/41 (TFS 1.2 load abort risk)");
}

void testFixAllSafeAndHistoryUndoRedo() {
  const ItemDefinitionStore catalog = buildTestCatalog();
  const ClientVersion tfs_cv = makeClient(1, 1098, "10.98", 57, 3, ItemDataSource::OTB);

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  MapFormatProfile prof = resolveDefaultMapFormatProfile(tfs_cv);
  prof.compress_gzip = true;
  map.setFormatProfile(prof);
  auto ver = map.getVersion();
  ver.items_major_version = 2; ver.items_minor_version = 7;
  map.setVersion(ver);

  auto empty_house = std::make_unique<House>(10);
  empty_house->name = "Ghost House";
  empty_house->entry_position = Position{1, 1, 7};
  map.addHouse(std::move(empty_house));
  placeGround(map, catalog, {1, 1, 7})->addHouseExitId(10);

  auto live_house = std::make_unique<House>(11);
  live_house->name = "Active House";
  map.addHouse(std::move(live_house));
  Tile *ht = placeGround(map, catalog, {2, 2, 7});
  ht->setHouseId(11);
  ht->addItemDirect(std::make_unique<Item>(200));
  ht->addItemDirect(std::make_unique<Item>(201));

  Tile *crt = placeGround(map, catalog, {3, 3, 7});
  auto cr = std::make_unique<Creature>("Dragon", 3, 2, false);
  cr->alternatives.push_back(CreatureAlternative{.name = "Hatchling", .spawn_time = 4});
  crt->setCreature(std::move(cr));

  Tile *dept = placeGround(map, catalog, {4, 4, 7});
  dept->addItemDirect(std::make_unique<Item>(204));
  auto bag = std::make_unique<Item>(205);
  bag->addContainerItem(std::make_unique<Item>(204));
  bag->addContainerItem(std::make_unique<Item>(201));
  dept->addItemDirect(std::move(bag));

  Tile *stack_t = placeGround(map, catalog, {5, 5, 7});
  for (int i = 0; i < 10; ++i) stack_t->addItemDirect(std::make_unique<Item>(201));

  MapParityValidator validator;
  const ParityScanReport before = validator.scan(map, &catalog, 1u, &tfs_cv);
  require(before.fixable_count >= 7u && countRule(before, ParityRuleId::TileStackOverflow) == 1u,
          "Expected all auto-fixable issues plus non-fixable P0-18");

  const EffectiveFormatRules rules = resolveFormatRules(
      map.getFormatProfile(), &tfs_cv, ver.items_major_version, ver.items_minor_version);
  // Verify single-issue fixIssue() + Undo
  const ParityIssue single_gzip = [&]() {
    for (const auto &i : before.issues) {
      if (i.rule == ParityRuleId::GzipUnsupportedOnTfs) return i;
    }
    throw std::runtime_error("Missing GZIP issue");
  }();
  HistoryManager single_hist;
  require(validator.fixIssue(map, &catalog, rules, single_gzip, &single_hist).map_properties_changed &&
              !map.getFormatProfile().compress_gzip,
          "Single-issue fixIssue(GZIP) failed");
  require(!single_hist.undo(&map, &catalog).empty() && map.getFormatProfile().compress_gzip,
          "Undo of single-issue fixIssue(GZIP) failed");
  require(!single_hist.redo(&map, &catalog).empty() && !map.getFormatProfile().compress_gzip &&
              !single_hist.undo(&map, &catalog).empty() && map.getFormatProfile().compress_gzip,
          "Redo/Undo of single-issue fixIssue(GZIP) failed");

  HistoryManager history;
  const ParityFixResult fix_res =
      validator.fixAllSafe(map, &catalog, rules, before.issues, &history);
  require(fix_res.anyChanged() && fix_res.houses_removed == 1u &&
              fix_res.map_properties_changed && history.canUndo(),
          "fixAllSafe must apply fixes in one undoable operation");

  require(map.getHouse(10) == nullptr && map.getHouse(11) != nullptr &&
              !map.getTile({1, 1, 7})->hasHouseExit(10),
          "P0-09 fix failed");
  require(map.getTile({2, 2, 7})->getItemCount() == 1u &&
              map.getTile({2, 2, 7})->getItem(0)->getServerId() == 201u,
          "P0-14 fix failed");
  require(map.getTile({3, 3, 7})->getCreature()->spawn_time == 10 &&
              map.getTile({3, 3, 7})->getCreature()->alternatives[0].spawn_time == 10,
          "P0-11 fix failed");
  require(map.getTile({4, 4, 7})->getItemCount() == 1u &&
              map.getTile({4, 4, 7})->getItem(0)->getContainerItems().size() == 1u,
          "P0-15 fix failed");
  require(map.getVersion().items_major_version == 3u &&
              map.getVersion().items_minor_version == 57u &&
              !map.getFormatProfile().compress_gzip &&
              map.getTile({5, 5, 7})->getItemCount() == 10u,
          "P0-17/P1-09 fix or P0-18 preservation failed");

  const ParityScanReport &after_fix = validator.scan(map, &catalog, 1u, &tfs_cv);
  require(after_fix.error_count == 0u && after_fix.fixable_count == 0u &&
              countRule(after_fix, ParityRuleId::TileStackOverflow) == 1u,
          "Post-fix scan must have 0 errors and 0 fixable issues");

  require(!history.undo(&map, &catalog).empty(), "Undo must succeed");
  require(map.getHouse(10) != nullptr && map.getTile({1, 1, 7})->hasHouseExit(10) &&
              map.getTile({2, 2, 7})->getItemCount() == 2u &&
              map.getTile({3, 3, 7})->getCreature()->spawn_time == 3 &&
              map.getTile({4, 4, 7})->getItemCount() == 2u &&
              map.getVersion().items_major_version == 2u &&
              map.getFormatProfile().compress_gzip,
          "Undo must restore every tile, house, exit ref, and header property");
  const ParityScanReport &after_undo = validator.scan(map, &catalog, 1u, &tfs_cv);
  require(after_undo.fixable_count == before.fixable_count &&
              after_undo.error_count == before.error_count,
          "Post-undo scan must reproduce original issue counts");

  require(!history.redo(&map, &catalog).empty(), "Redo must succeed");
  const ParityScanReport &after_redo = validator.scan(map, &catalog, 1u, &tfs_cv);
  require(after_redo.error_count == 0u && after_redo.fixable_count == 0u,
          "Post-redo scan must have 0 errors and 0 fixable issues");

  // OTBM V1 with valid items 3.57 on TFS must emit auto-fixable Error -> V3 + Undo restores V1
  {
    ChunkedMap v1map;
    v1map.createNew(32, 32, 1098);
    MapFormatProfile p = resolveDefaultMapFormatProfile(tfs_cv);
    p.otbm_version = OtbmVersion::V1;
    v1map.setFormatProfile(p);
    auto v = v1map.getVersion();
    v.otbm_version = toRawOtbmVersion(OtbmVersion::V1);
    v.items_major_version = 3; v.items_minor_version = 57;
    v1map.setVersion(v);
    MapParityValidator v1val;
    const ParityScanReport v1rep = v1val.scan(v1map, &catalog, 1u, &tfs_cv);
    require(countRule(v1rep, ParityRuleId::InvalidHeaderItemsVersion, ParitySeverity::Error) == 1u &&
                countRule(v1rep, ParityRuleId::OtbmV1Deprecated, ParitySeverity::Warning) == 1u,
            "TFS + V1 + 3.57 must emit InvalidHeaderItemsVersion Error & OtbmV1Deprecated Warning");
    const EffectiveFormatRules v1rules = resolveFormatRules(v1map.getFormatProfile(), &tfs_cv, 3, 57);
    HistoryManager v1hist;
    require(v1val.fixAllSafe(v1map, &catalog, v1rules, v1rep.issues, &v1hist).map_properties_changed &&
                v1map.getFormatProfile().otbm_version == OtbmVersion::V3 &&
                v1val.scan(v1map, &catalog, 1u, &tfs_cv).error_count == 0u,
            "fixAllSafe must upgrade unsupported TFS V1 to V3");
    require(!v1hist.undo(&v1map, &catalog).empty() &&
                v1map.getFormatProfile().otbm_version == OtbmVersion::V1,
            "Undo of V1 upgrade must restore V1");
    require(!v1hist.redo(&v1map, &catalog).empty() &&
                v1map.getFormatProfile().otbm_version == OtbmVersion::V3 &&
                !v1hist.undo(&v1map, &catalog).empty() &&
                v1map.getFormatProfile().otbm_version == OtbmVersion::V1,
            "Redo/Undo of V1 upgrade must toggle V3/V1");
    MapFormatProfile srv_p = p;
    srv_p.server_family = ServerFamily::Srv;
    v1map.setFormatProfile(srv_p);
    const ParityScanReport srv_rep = v1val.scan(v1map, &catalog, 1u, nullptr);
    require(countRule(srv_rep, ParityRuleId::InvalidHeaderItemsVersion) == 0u &&
                countRule(srv_rep, ParityRuleId::OtbmV1Deprecated, ParitySeverity::Warning) == 1u,
            "SRV + V1 must emit only OtbmV1Deprecated Warning");
  }
}

void testFluidRemapUndoRedo() {
  const ItemDefinitionStore catalog = buildTestCatalog();
  const ClientVersion tfs_cv = makeClient(1, 1098, "10.98", 57, 3, ItemDataSource::OTB);

  // Fluid mapping TFS -> Canary + undoable remapFluidSubtypes()
  {
    ChunkedMap map;
    map.createNew(64, 64, 1098);
    MapFormatProfile tfs_prof = resolveDefaultMapFormatProfile(tfs_cv);
    map.setFormatProfile(tfs_prof);

    Tile *t = placeGround(map, catalog, {10, 10, 7});
    t->addItemDirect(std::make_unique<Item>(209, LIQUID_BLOOD));
    t->addItemDirect(std::make_unique<Item>(210, LIQUID_WATER));
    auto bag = std::make_unique<Item>(205);
    bag->addContainerItem(std::make_unique<Item>(209, LIQUID_SLIME));
    t->addItemDirect(std::move(bag));

    HistoryManager history;
    const ParityFixResult remapped = MapParityValidator::remapFluidSubtypes(
        map, &catalog, FluidMapping::Tfs, FluidMapping::Canary, &history);
    require(remapped.items_modified == 2u && history.canUndo() &&
                t->getItem(0)->getSubtype() == SequentialFluids::kBlood &&
                t->getItem(1)->getSubtype() == SequentialFluids::kWater &&
                t->getItem(2)->getContainerItems()[0]->getSubtype() == SequentialFluids::kSlime,
            "remapFluidSubtypes failed");

    require(!history.undo(&map, &catalog).empty() &&
                t->getItem(0)->getSubtype() == LIQUID_BLOOD &&
                t->getItem(2)->getContainerItems()[0]->getSubtype() == LIQUID_SLIME,
            "Fluid remap undo failed");
    require(!history.redo(&map, &catalog).empty() &&
                t->getItem(0)->getSubtype() == SequentialFluids::kBlood &&
                t->getItem(2)->getContainerItems()[0]->getSubtype() == SequentialFluids::kSlime,
            "Fluid remap redo failed");
  }
}

void testTfs800HeaderWarningAndMixedNpcSpawnExtraction() {
  const ItemDefinitionStore catalog = buildTestCatalog();

  // P0-03: TFS 8.00 client (OTB 2.7) with map header items 3.3 -> Warning (fixable to 2.7 + Undo/Redo)
  {
    const ClientVersion tfs800 = makeClient(5, 800, "8.00", 7, 2, ItemDataSource::OTB);
    ChunkedMap map;
    map.createNew(64, 64, 800, toRawOtbmVersion(OtbmVersion::V3), 3, 3, "Tfs800Hdr");
    map.setFormatProfile(resolveDefaultMapFormatProfile(tfs800));
    placeGround(map, catalog, {5, 5, 7});

    MapParityValidator val;
    const ParityScanReport &rep = val.scan(map, &catalog, 1u, &tfs800);
    require(countRule(rep, ParityRuleId::InvalidHeaderItemsVersion, ParitySeverity::Warning) == 1u &&
                rep.fixable_count == 1u,
            "P0-03: TFS 8.00 with items 3.3 must emit fixable Warning");

    const EffectiveFormatRules rules = resolveFormatRules(map.getFormatProfile(), &tfs800, 3u, 3u);
    HistoryManager hist;
    const auto fix = val.fixAllSafe(map, &catalog, rules, rep.issues, &hist);
    require(fix.map_properties_changed && map.getVersion().items_major_version == 2u &&
                map.getVersion().items_minor_version == 7u &&
                val.scan(map, &catalog, 1u, &tfs800).empty(),
            "P0-03: fixAllSafe must normalize TFS 8.00 header 3.3 -> 2.7");
    require(!hist.undo(&map, &catalog).empty() &&
                map.getVersion().items_major_version == 3u &&
                map.getVersion().items_minor_version == 3u,
            "P0-03: undo must restore original 3.3 header");
    require(!hist.redo(&map, &catalog).empty() &&
                map.getVersion().items_major_version == 2u &&
                map.getVersion().items_minor_version == 7u,
            "P0-03: redo must reapply 2.7 header");
  }

  // NEW: Canary MixedMonsterNpcSpawn detection + atomic MixedSpawnExtractor + Undo/Redo
  {
    const ClientVersion canary_cv = makeClient(3, 1525, "15.25", 4, 4, ItemDataSource::Protobuf);
    ChunkedMap map;
    map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4, "CanaryMixed");
    map.setFormatProfile(resolveDefaultMapFormatProfile(canary_cv));

    // Case A: Dual-kind spawn center at (10,10,7) covering Monster at (10,10,7) and NPC at (12,10,7)
    Tile *tDualCenter = placeGround(map, catalog, {10, 10, 7});
    tDualCenter->setSpawn(std::make_unique<Spawn>(Position{10, 10, 7}, 3,
                                                  SpawnKind::Monster | SpawnKind::Npc, 3));
    tDualCenter->setMonster(std::make_unique<Creature>("Rabbit", 60, 2, false));
    placeGround(map, catalog, {12, 10, 7})->setNpc(std::make_unique<Creature>("Loui", 60, 2, true));

    // Case B: Monster-only spawn at (30,10,7) with orphan NPC at (31,10,7)
    Tile *tMonOnly = placeGround(map, catalog, {30, 10, 7});
    tMonOnly->setSpawn(std::make_unique<Spawn>(Position{30, 10, 7}, 2, SpawnKind::Monster, 0));
    tMonOnly->setMonster(std::make_unique<Creature>("Rat", 60, 2, false));
    placeGround(map, catalog, {31, 10, 7})->setNpc(std::make_unique<Creature>("Guide", 60, 2, true));

    MapParityValidator val;
    const ParityScanReport &before = val.scan(map, &catalog, 1u, &canary_cv);
    require(countRule(before, ParityRuleId::MixedMonsterNpcSpawn, ParitySeverity::Warning) == 2u &&
                before.fixable_count == 2u,
            "Canary must flag both dual-kind spawn and orphan NPC inside Monster spawn");

    const EffectiveFormatRules rules = resolveFormatRules(map.getFormatProfile(), &canary_cv, 4u, 4u);
    HistoryManager hist;
    const auto fix = val.fixAllSafe(map, &catalog, rules, before.issues, &hist);
    require(fix.anyChanged() && hist.canUndo(), "MixedMonsterNpcSpawn auto-fix must mutate with Undo");

    // Both centers are now pure Monster-only; extracted pure NPC spawns cover Loui and Guide with radius >= 1
    require(map.getTile({10, 10, 7})->getSpawn()->isMonsterOnly() &&
                map.getTile({10, 10, 7})->getSpawn()->radius == 3 &&
                map.getTile({12, 10, 7})->getSpawn() != nullptr &&
                map.getTile({12, 10, 7})->getSpawn()->isNpcOnly() &&
                map.getTile({12, 10, 7})->getSpawn()->npc_radius >= 1 &&
                map.getTile({12, 10, 7})->getNpc()->name == "Loui" &&
                map.getTile({31, 10, 7})->getSpawn() != nullptr &&
                map.getTile({31, 10, 7})->getSpawn()->isNpcOnly() &&
                map.getTile({31, 10, 7})->getSpawn()->npc_radius >= 1 &&
                map.getTile({31, 10, 7})->getNpc()->name == "Guide",
            "MixedSpawnExtractor must split dual/orphan NPCs into standalone NPC spawns (radius >= 1)");

    const ParityScanReport &after = val.scan(map, &catalog, 1u, &canary_cv);
    require(countRule(after, ParityRuleId::MixedMonsterNpcSpawn) == 0u,
            "Post-extraction Canary map must have 0 MixedMonsterNpcSpawn issues");

    require(!hist.undo(&map, &catalog).empty() &&
                map.getTile({10, 10, 7})->getSpawn()->isDualKind() &&
                !map.getTile({12, 10, 7})->hasSpawn() &&
                !map.getTile({31, 10, 7})->hasSpawn(),
            "Undo must atomically restore original dual/orphan spawn layout");
    require(!hist.redo(&map, &catalog).empty() &&
                map.getTile({10, 10, 7})->getSpawn()->isMonsterOnly() &&
                map.getTile({12, 10, 7})->getSpawn()->isNpcOnly() &&
                map.getTile({31, 10, 7})->getSpawn()->isNpcOnly(),
            "Redo must atomically reapply NPC spawn extraction");
  }
}
} // namespace
#include "Tests/MapParityValidatorExtraCases.h"
TME_TEST_MAIN(MapParityValidatorTests) {
  try {
    testIncrementalChunkCacheAndPurge();
    testCanaryParityRules();
    testTfsParityRules();
    testFixAllSafeAndHistoryUndoRedo();
    testFluidRemapUndoRedo();
    testTfs800HeaderWarningAndMixedNpcSpawnExtraction();
    MapParityValidatorExtraCases::runAll();
    std::cout << "MapParityValidatorTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MapParityValidatorTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
