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
#include "Presentation/Overlays/OverlayManager.h"
#include "Presentation/Overlays/ParityWarningOverlay.h"
#include "Services/ConfigService.h"
#include "Services/Map/MapParityValidator.h"
#include "Services/ViewSettings.h"
#include "Tests/TestImGuiHarness.h"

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
using namespace MapEditor::Presentation;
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
                 uint16_t deequip = 0) {
    ItemType t;
    t.server_id = sid; t.client_id = cid; t.group = grp;
    t.flags = flags; t.item_type = itype; t.transform_de_equip_to = deequip;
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
  add(207, 207, ItemGroup::None, ItemFlag::None, ItemTypeEnum::None, 208);
  add(208, 0, ItemGroup::None);
  add(209, 209, ItemGroup::Fluid);
  add(210, 210, ItemGroup::Splash);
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

class FakeCamera final : public ICoordinateTransformer {
public:
  float zoom = 1.0f;
  int floor = 7;
  glm::vec2 vp_pos{0.0f, 0.0f};
  glm::vec2 vp_size{640.0f, 480.0f};
  glm::vec2 cam_pos{0.0f, 0.0f};

  Position screenToTile(const glm::vec2 &p) const override {
    const float px = Config::Rendering::TILE_SIZE * zoom;
    return Position{static_cast<int32_t>((p.x - vp_pos.x) / px + cam_pos.x),
                    static_cast<int32_t>((p.y - vp_pos.y) / px + cam_pos.y),
                    static_cast<int16_t>(floor)};
  }
  glm::vec2 tileToScreen(const Position &t) const override {
    const float px = Config::Rendering::TILE_SIZE * zoom;
    return {vp_pos.x + (static_cast<float>(t.x) - cam_pos.x) * px,
            vp_pos.y + (static_cast<float>(t.y) - cam_pos.y) * px};
  }
  glm::vec2 getCameraPosition() const override { return cam_pos; }
  float getZoom() const override { return zoom; }
  int getCurrentFloor() const override { return floor; }
  glm::vec2 getViewportPos() const override { return vp_pos; }
  glm::vec2 getViewportSize() const override { return vp_size; }
};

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
              r4.stats.chunks_reused == 15u && validator.getCachedChunkCount() == 15u,
          "Emptied chunk must be purged from cache");

  // Catalog epoch bump & format profile change invalidate full cache
  const ParityScanReport &r5 = validator.scan(map, &catalog, 2u, &tfs_cv);
  require(r5.stats.chunks_rescanned == 15u && r5.stats.chunks_reused == 0u,
          "Catalog epoch bump must invalidate chunk cache");

  prof.server_family = ServerFamily::Canary;
  prof.use_attribute_map = true;
  map.setFormatProfile(prof);
  const ParityScanReport &r6 = validator.scan(map, &catalog, 2u, &canary_cv);
  require(r6.stats.chunks_rescanned == 15u && r6.stats.chunks_reused == 0u,
          "Format rules hash change must invalidate chunk cache");
}

void testCanaryParityRulesAndAttributeMapSafety() {
  const ItemDefinitionStore catalog = buildTestCatalog();
  const ClientVersion canary_cv = makeClient(3, 1525, "15.25", 4, 4, ItemDataSource::Protobuf);
  MapParityValidator validator;

  // A) Canary strict (use_attribute_map = false)
  {
    ChunkedMap map;
    map.createNew(64, 64, 1525);
    MapFormatProfile prof = resolveDefaultMapFormatProfile(canary_cv);
    prof.use_attribute_map = false;
    prof.otbm_version = OtbmVersion::V1;
    map.setFormatProfile(prof);
    auto ver = map.getVersion();
    ver.items_major_version = 0; ver.items_minor_version = 0;
    map.setVersion(ver);

    // P0-03/P0-05: serverId>65535, desc, podium, tier, duration, generic, opaque
    Tile *t1 = placeGround(map, catalog, {5, 5, 7});
    auto it = std::make_unique<Item>(70000);
    it->setDescription("Custom desc");
    it->setTier(3);
    it->setDuration(5000);
    PodiumData pod;
    pod.look_type = 128;
    it->setPodiumData(pod);
    it->setGenericAttribute("custom_key", int64_t{42});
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

    // P1-28: transformDeEquipTo & clientId == 0
    Tile *t2 = placeGround(map, catalog, {7, 5, 7});
    t2->addItemDirect(std::make_unique<Item>(207));
    t2->addItemDirect(std::make_unique<Item>(208));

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
                countRule(rep, ParityRuleId::IncompatibleItemAttributes) >= 7u,
            "P0-03/P0-05 failed");
    require(countRule(rep, ParityRuleId::SpawnTimeBelowMinimum) == 0u,
            "P0-11 Canary 1s spawntime must pass");
    require(countRule(rep, ParityRuleId::HouseTileDroppedItem, ParitySeverity::Warning) == 3u, "P0-14 Canary failed");
    require(countRule(rep, ParityRuleId::DeEquipTransformItem, ParitySeverity::Warning) == 1u, "P1-28 deequip failed");
    require(countRule(rep, ParityRuleId::ZeroClientIdItem, ParitySeverity::Warning) == 1u, "P1-28 clientId=0 failed");
    require(countRule(rep, ParityRuleId::FlagOnlyTile, ParitySeverity::Warning) == 2u, "P1-29 failed");
    require(countRule(rep, ParityRuleId::InvalidZoneConfiguration, ParitySeverity::Error) == 1u &&
                countRule(rep, ParityRuleId::InvalidZoneConfiguration, ParitySeverity::Warning) >= 1u,
            "P1-12 Canary zone rules failed");
    require(countRule(rep, ParityRuleId::OversizedString, ParitySeverity::Error) == 1u &&
                countRule(rep, ParityRuleId::UnsafeStringBytes, ParitySeverity::Warning) == 1u &&
                countRule(rep, ParityRuleId::InvalidTownMetadata, ParitySeverity::Warning) == 2u,
            "P2-10 string/town rules failed");
    require(countRule(rep, ParityRuleId::EmptySpawnRegion, ParitySeverity::Info) == 1u, "P2-08 failed");
  }

  // B) #59 Canary AttributeMap (128) safety (use_attribute_map = true)
  {
    ChunkedMap map;
    map.createNew(64, 64, 1525);
    MapFormatProfile prof = resolveDefaultMapFormatProfile(canary_cv);
    prof.use_attribute_map = true;
    map.setFormatProfile(prof);

    Tile *t = placeGround(map, catalog, {5, 5, 7});
    auto item = std::make_unique<Item>(201);
    item->setDescription("Preserved in AttrMap");
    item->setTier(2);
    PodiumData pod;
    pod.look_type_ex = 206;
    item->setPodiumData(pod);
    item->setActionId(static_cast<uint16_t>(70000)); item->setGenericAttribute("aid", int64_t{70000});
    item->setUniqueId(static_cast<uint16_t>(-1)); item->setGenericAttribute("uid", int64_t{-1});
    item->setGenericAttribute("", std::string{"bad"});
    item->setGenericAttribute("__world.internal", int64_t{1});
    item->setGenericAttribute("name", int64_t{42});
    item->setGenericAttribute("writer", bool{true});
    item->setGenericAttribute("date", std::string{"not-an-int"});
    item->setGenericAttribute("subtype", int64_t{70000});
    item->setGenericAttribute("safe_custom", std::string{"ok"});
    t->addItemDirect(std::move(item));

    auto bad_date = std::make_unique<Item>(201);
    bad_date->setGenericAttribute("date", int64_t{5000000000LL});
    t->addItemDirect(std::move(bad_date));

    // Stale overridden aid (action_id=100 != 70000&0xFFFF), non-int uid, and valid name/date must NOT trigger
    auto clean = std::make_unique<Item>(201);
    clean->setActionId(100);
    clean->setGenericAttribute("aid", int64_t{70000});
    clean->setGenericAttribute("uid", std::string{"ignored-by-codec"});
    clean->setGenericAttribute("name", std::string{"Magic Sword"});
    clean->setGenericAttribute("date", int64_t{1700000000});
    t->addItemDirect(std::move(clean));

    const ParityScanReport &rep = validator.scan(map, &catalog, 1u, &canary_cv);
    require(countRule(rep, ParityRuleId::IncompatibleItemAttributes) == 0u,
            "Full Canary AttrMap must accept desc, tier, LookTypeEx, safe custom attrs");
    require(countRule(rep, ParityRuleId::CanaryAttributeMapUnsafe, ParitySeverity::Error) == 9u &&
                countRule(rep, ParityRuleId::CanaryAttributeMapUnsafe, ParitySeverity::Warning) == 0u,
            "#59 must emit Error on emitted overflow aid/uid, empty/__world.*, wrong-type/out-of-i32 name/writer/date, bad subtype");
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

  // P0-03: podium + LookTypeEx + tier (< 1097 vs >= 1097)
  Tile *pod_t = placeGround(map, catalog, {5, 2, 7});
  auto pitem = std::make_unique<Item>(206);
  PodiumData pod;
  pod.look_type = 128;
  pod.look_type_ex = 201;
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
  require(countRule(rep1098, ParityRuleId::IncompatibleItemAttributes) == 1u,
          "TFS 10.98 allows tier & attr 40, warning only on LookTypeEx");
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

void testAnalyzeFormatChangeAndFluidRemapUndoRedo() {
  const ItemDefinitionStore catalog = buildTestCatalog();
  const ClientVersion canary_cv = makeClient(3, 1525, "15.25", 4, 4, ItemDataSource::Protobuf);
  const ClientVersion tfs_cv = makeClient(1, 1098, "10.98", 57, 3, ItemDataSource::OTB);

  // 1) Canary AttrMap ON -> OFF + GZIP + items 0.0 -> 4.4 + disabling Canary zones
  {
    ChunkedMap map;
    map.createNew(64, 64, 1525);
    MapFormatProfile cur = resolveDefaultMapFormatProfile(canary_cv);
    cur.use_attribute_map = true;
    map.setFormatProfile(cur);
    auto ver = map.getVersion();
    ver.items_major_version = 0; ver.items_minor_version = 0;
    map.setVersion(ver);

    Tile *t = placeGround(map, catalog, {5, 5, 7});
    auto it = std::make_unique<Item>(70000);
    it->setDescription("Canary AttrMap desc");
    it->setTier(4);
    PodiumData pod;
    pod.look_type = 128;
    it->setPodiumData(pod);
    it->setGenericAttribute("quest_tag", std::string{"abc"});
    t->addItemDirect(std::move(it));

    auto cz = std::make_unique<CanaryZoneStore>();
    cz->addZone(1, "BossRoom");
    cz->addZoneId({5, 5, 7}, 1);
    cz->addZoneId({6, 5, 7}, 1);
    map.setZoneStore(std::move(cz));

    MapFormatProfile proposed = cur;
    proposed.use_attribute_map = false;
    proposed.compress_gzip = true;
    proposed.zone_system_id.clear();

    const FormatChangeAnalysis a = MapParityValidator::analyzeFormatChange(
        map, &catalog, cur, proposed, &canary_cv, nullptr, 4u, 4u);
    require(!a.hasBlockers() && a.gzip_changed && a.header_items_upgraded &&
                a.lossy_desc_count == 1u && a.lossy_podium_count == 1u &&
                a.lossy_tier_count == 1u && a.lossy_custom_attr_count == 1u &&
                a.lossy_server_id_overflow_count == 1u &&
                a.lossy_canary_zone_tile_count == 2u,
            "Canary AttrMap ON -> OFF analysis counts mismatch");
  }

  // 2) Canary -> TFS ID space change + ambiguous catalog count + workspace conflict + GZIP on TFS
  {
    ChunkedMap map;
    map.createNew(64, 64, 1525);
    MapFormatProfile canary_prof = resolveDefaultMapFormatProfile(canary_cv);
    map.setFormatProfile(canary_prof);

    Tile *t = placeGround(map, catalog, {4, 4, 7});
    t->addItemDirect(std::make_unique<Item>(500));
    t->addItemDirect(std::make_unique<Item>(500));

    MapFormatProfile tfs_prof = resolveDefaultMapFormatProfile(tfs_cv);
    tfs_prof.compress_gzip = true;

    const FormatChangeAnalysis a = MapParityValidator::analyzeFormatChange(
        map, &catalog, canary_prof, tfs_prof, &tfs_cv, &canary_prof);
    require(a.hasBlockers() && a.id_space_changed &&
                a.ambiguous_client_to_server_count == 2u &&
                a.catalog_ambiguous_client_id_count == 1u &&
                a.workspace_tab_conflict && a.hasWarnings(),
            "Canary -> TFS analysis blockers/warnings mismatch");
  }

  // 3) Fluid mapping TFS -> Canary + undoable remapFluidSubtypes()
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

    MapFormatProfile proposed = tfs_prof;
    proposed.fluid_mapping = FluidMapping::Canary;
    const FormatChangeAnalysis a = MapParityValidator::analyzeFormatChange(
        map, &catalog, tfs_prof, proposed, &tfs_cv);
    require(a.fluid_mapping_changed && a.fluid_item_count == 2u,
            "Expected 2 remappable fluid items");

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

void testViewSettingsAndParityWarningOverlay() {
  ViewSettings vs;
  require(vs.show_parity_warnings && vs.use_wall_hook_fallback,
          "ViewSettings parity toggles must default true");

  ConfigService cfg;
  vs.show_parity_warnings = false;
  vs.use_wall_hook_fallback = false;
  vs.saveToConfig(cfg);
  ViewSettings loaded;
  loaded.loadFromConfig(cfg);
  require(!loaded.show_parity_warnings && !loaded.use_wall_hook_fallback,
          "ViewSettings persistence failed");

  TestHarness::ScopedHeadlessImGui imgui;
  const ItemDefinitionStore catalog = buildTestCatalog();
  const ClientVersion tfs_cv = makeClient(1, 1098, "10.98", 57, 3, ItemDataSource::OTB);

  ChunkedMap map;
  map.createNew(128, 128, 1098);
  map.setFormatProfile(resolveDefaultMapFormatProfile(tfs_cv));

  placeGround(map, catalog, {2, 2, 7})->addItemDirect(std::make_unique<Item>(204)); // Error
  Tile *warn_t = placeGround(map, catalog, {4, 2, 7});
  for (int i = 0; i < 10; ++i) warn_t->addItemDirect(std::make_unique<Item>(201));  // Warning
  placeGround(map, catalog, {6, 2, 7})->setSpawn(std::make_unique<Spawn>(Position{6, 2, 7}, 1)); // Info
  placeGround(map, catalog, {2, 2, 6})->addItemDirect(std::make_unique<Item>(204)); // Floor 6
  placeGround(map, catalog, {100, 100, 7})->addItemDirect(std::make_unique<Item>(204)); // Offscreen

  MapParityValidator validator;
  const ParityScanReport &rep = validator.scan(map, &catalog, 1u, &tfs_cv);
  require(rep.error_count == 3u && rep.warning_count == 1u && rep.info_count == 1u,
          "Unexpected counts for overlay test map");
  require(validator.getTileWorstSeverity({2, 2, 7}) == ParitySeverity::Error &&
              validator.getTileWorstSeverity({4, 2, 7}) == ParitySeverity::Warning &&
              !validator.getTileWorstSeverity({6, 2, 7}).has_value(),
          "Tile severity lookup mismatch");

  FakeCamera cam;
  ParityWarningOverlay overlay;
  overlay.setValidator(&validator);

  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const int vtx_before = dl->VtxBuffer.Size;
    overlay.render(dl, cam, &map, 7, true);
    require(overlay.getLastRenderedMarkerCount() == 2u && dl->VtxBuffer.Size > vtx_before,
            "Floor 7 viewport must draw exactly 2 markers");
    cam.zoom = 0.2f;
    overlay.render(dl, cam, &map, 7, true);
    require(overlay.getLastRenderedMarkerCount() == 2u, "Low-zoom LOD must render 2 markers");
    cam.zoom = 0.4f;
    overlay.render(dl, cam, &map, 7, true);
    require(overlay.getLastRenderedMarkerCount() == 2u, "Medium-zoom LOD must render 2 markers");
    cam.zoom = 1.0f;
    overlay.render(dl, cam, &map, 7, false);
    require(overlay.getLastRenderedMarkerCount() == 0u, "Disabled toggle must draw 0");
    cam.floor = 6;
    overlay.render(dl, cam, &map, 6, true);
    require(overlay.getLastRenderedMarkerCount() == 1u, "Floor 6 must draw 1 marker");
    ChunkedMap other_map;
    other_map.createNew(32, 32, 1098);
    overlay.render(dl, cam, &other_map, 6, true);
    require(overlay.getLastRenderedMarkerCount() == 0u, "Mismatched map must draw 0");
  });

  OverlayManager mgr;
  mgr.setParityValidator(&validator);
  require(mgr.getParityValidator() == &validator, "OverlayManager validator binding failed");
  TestHarness::runImGuiFrame([&]() {
    cam.floor = 7;
    ViewSettings rvs;
    rvs.show_grid = rvs.show_special_tiles = rvs.show_houses = false;
    rvs.highlight_locked_doors = rvs.show_zones = rvs.show_missing_ground = false;
    rvs.show_creatures = false;
    rvs.show_parity_warnings = true;
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const int vtx_before = dl->VtxBuffer.Size;
    UI::WorldOverlayRequest req{.drawList = dl, .camera = &cam, .map = &map, .viewSettings = &rvs};
    mgr.renderWorldOverlays(req);
    require(dl->VtxBuffer.Size > vtx_before, "OverlayManager must render ParityWarningOverlay");
  });
}
} // namespace
#include "Tests/MapParityValidatorExtraCases.h"
int main() {
  try {
    testIncrementalChunkCacheAndPurge();
    testCanaryParityRulesAndAttributeMapSafety();
    testTfsParityRules();
    testFixAllSafeAndHistoryUndoRedo();
    testAnalyzeFormatChangeAndFluidRemapUndoRedo();
    testViewSettingsAndParityWarningOverlay();
    MapParityValidatorExtraCases::runAll();
    std::cout << "MapParityValidatorTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MapParityValidatorTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
