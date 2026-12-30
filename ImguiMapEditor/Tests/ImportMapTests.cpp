#include "Application/Coordination/OperationCoordinator.h"
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Core/BrushId.h"
#include "Core/Config.h"
#include "Core/Feedback/ProgressTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/MapInstance.h"
#include "Domain/OpaqueTileData.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/HouseXmlWriter.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Presentation/Dialogs/ImportMapController.h"
#include "Presentation/Dialogs/ImportMonstersController.h"
#include "Services/ClientDataService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Map/MapBackupService.h"
#include "Services/Map/MapOtbmLoadService.h"
#include "Services/Map/MapSidecarLoader.h"
#include "Services/MapMergeService.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "UI/Dialogs/Import/ImportMapDialog.h"
#include "UI/Dialogs/Import/ImportMonstersDialog.h"
#include "Utils/PathUtf8.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::Services;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void drainCoordinator(AppLogic::OperationCoordinator &coord) {
  for (int i = 0; i < 3000 && coord.isRunning(); ++i) {
    coord.tick();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  require(!coord.isRunning(), "OperationCoordinator failed to finish");
}

void writeTextFile(const fs::path &path, std::string_view content) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  require(out.is_open(), "Failed to write file: " + Utils::fromUtf8Path(path));
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

void initCatalog(ClientDataService &cd,
                 ItemDataSource source = ItemDataSource::OTB) {
  cd.setDataSource(source);
  auto add = [&](uint16_t id, ItemGroup group, ItemTypeEnum itype = ItemTypeEnum::None) {
    ItemType t;
    t.server_id = id;
    t.client_id = id;
    t.group = group;
    t.item_type = itype;
    cd.getItemTypes().push_back(std::move(t));
  };
  add(100, ItemGroup::Ground);
  add(101, ItemGroup::Ground);
  add(200, ItemGroup::None);
  add(300, ItemGroup::Teleport, ItemTypeEnum::Teleport);
  add(400, ItemGroup::Fluid);
  add(500, ItemGroup::Ground); // Legacy stacked ground border item
  cd.rebuildItemIndexes();
}

Tile *putGround(ChunkedMap &map, const ClientDataService &cd,
                const Position &pos, uint16_t id = 100) {
  Tile *t = map.getOrCreateTile(pos);
  t->emplaceGround(id, cd.getItemTypeByServerId(id));
  return t;
}

std::unique_ptr<ChunkedMap> makeCanaryMap(uint16_t w, uint16_t h) {
  auto map = std::make_unique<ChunkedMap>();
  map->createNew(w, h, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  MapFormatProfile prof;
  prof.server_family = ServerFamily::Canary;
  prof.otbm_version = OtbmVersion::V5;
  prof.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
  prof.spawn_codec_id = std::string(SpawnCodecs::kCanarySplit);
  prof.zone_system_id = std::string(ZoneSystems::kCanary);
  prof.fluid_mapping = FluidMapping::Canary;
  map->setFormatProfile(prof);
  map->setZoneStore(std::make_unique<CanaryZoneStore>());
  return map;
}

std::unique_ptr<ChunkedMap> makeTfsMap(uint16_t w, uint16_t h) {
  auto map = std::make_unique<ChunkedMap>();
  map->createNew(w, h, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
  return map;
}

void testDefaultOffsetAndNegativeZClamping() {
  const UI::ImportMapDialog::ImportOptions default_dlg_opts{};
  const MapMergeService::MergeOptions default_merge_opts{};
  require(default_dlg_opts.offset == Position(0, 0, 0),
          "ImportMapDialog::ImportOptions default offset must be (0,0,0)");
  require(default_merge_opts.offset == Position(0, 0, 0),
          "MapMergeService::MergeOptions default offset must be (0,0,0)");

  ClientDataService cd;
  initCatalog(cd);
  auto dst_owned = makeTfsMap(64, 64);
  auto *dst_map = dst_owned.get();
  AppLogic::EditorSession session(
      std::make_unique<MapInstance>(std::move(dst_owned)), 1);

  auto src = makeTfsMap(64, 64);
  for (int16_t z = 7; z <= 15; ++z) {
    putGround(*src, cd, {10, 10, z}, 100);
  }

  MapMergeService merger;
  const auto res = merger.merge(session, *src, default_merge_opts,
                                &session.getHistoryManager());
  require(res.success && res.tiles_merged == 9 && res.tiles_skipped == 0,
          "Default merge must keep all floors z=7..15 with 0 skipped");
  for (int16_t z = 7; z <= 15; ++z) {
    require(dst_map->getTile({10, 10, z}) != nullptr,
            "Imported floor z=" + std::to_string(z) + " missing");
  }

  // Negative Z offset: z=7 -> z=6
  MapMergeService::MergeOptions neg_opts;
  neg_opts.offset = Position(0, 0, -1);
  auto src_neg = makeTfsMap(64, 64);
  putGround(*src_neg, cd, {12, 12, 7}, 101);
  const auto neg_res = merger.merge(session, *src_neg, neg_opts,
                                    &session.getHistoryManager());
  require(neg_res.success && neg_res.tiles_merged == 1 &&
              dst_map->getTile({12, 12, 6}) != nullptr &&
              dst_map->getTile({12, 12, 6})->getGround()->getServerId() == 101,
          "Negative Z offset -1 must shift z=7 to z=6");

  // Headless ImGui test: default offset & [-15, 15] Z clamping + quote trimming
  TestHarness::ScopedTempDir tmp("tme_import_dlg_ui");
  const fs::path dummy = tmp.path / "quoted map.otbm";
  writeTextFile(dummy, "OTBM");
  TestHarness::ScopedHeadlessImGui imgui;
  UI::ImportMapDialog dlg;
  dlg.show();
  TestHarness::runImGuiFrame([&]() { (void)dlg.render(); });
  require(dlg.isOpen() && dlg.getOptions().offset == Position(0, 0, 0),
          "Opened ImportMapDialog must default to (0,0,0)");

  UI::ImportMapDialog::ImportOptions clamped = dlg.getOptions();
  clamped.offset = Position(90000, -90000, -25);
  dlg.setOptions(clamped);
  require(dlg.getOptions().offset.x == Config::Map::MAX_SIZE &&
              dlg.getOptions().offset.y == -Config::Map::MAX_SIZE &&
              dlg.getOptions().offset.z == -Config::Map::MAX_FLOOR,
          "ImportMapDialog must clamp X/Y to [-65535,65535] and Z to [-15,15]");
  clamped.offset = Position(0, 0, 22);
  dlg.setOptions(clamped);
  require(dlg.getOptions().offset.z == Config::Map::MAX_FLOOR,
          "ImportMapDialog must clamp Z upper bound to 15");
  clamped.offset = Position(0, 0, -3);
  dlg.setOptions(clamped);
  require(dlg.getOptions().offset.z == -3,
          "ImportMapDialog must allow negative Z offsets");

  dlg.setInlineError("Simulated read error");
  TestHarness::runImGuiFrame([&]() { (void)dlg.render(); });
  require(dlg.isOpen() && dlg.getInlineError() == "Simulated read error",
          "ImportMapDialog must remain open when inline error is set");

  std::cout << "[PASS] Default offset (0,0,0), negative Z & dialog clamping\n";
}

void testWorkerConstClientDataSafety() {
  TestHarness::ScopedTempDir tmp("tme_import_worker_const");
  ClientDataService cd;
  initCatalog(cd);
  CreatureType known;
  known.name = "KnownOrc";
  known.is_npc = false;
  known.outfit.lookType = 5;
  cd.upsertCreatureType(known, true);

  auto src = makeTfsMap(32, 32);
  putGround(*src, cd, {5, 5, 7}, 100);
  putGround(*src, cd, {6, 5, 7}, 100);
  src->setSpawnFile("worker-spawn.xml");

  const fs::path otbm_path = tmp.path / "worker.otbm";
  const auto wres = IO::OtbmWriter::write(otbm_path, *src, OtbmVersion::V3,
                                          &cd.getItemDefinitionStore());
  require(wres.success, "Failed to write worker test OTBM: " + wres.error);

  writeTextFile(
      tmp.path / "worker-spawn.xml",
      "<spawns>\n"
      "  <spawn centerx=\"5\" centery=\"5\" centerz=\"7\" radius=\"2\">\n"
      "    <monster name=\"ShadowWraith\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>\n"
      "    <monster name=\"LocalGuard\" x=\"1\" y=\"0\" z=\"7\" spawntime=\"60\"/>\n"
      "  </spawn>\n"
      "</spawns>\n");
  writeTextFile(
      tmp.path / "creatures.xml",
      "<creatures>\n"
      "  <monsters>\n"
      "    <monster name=\"LocalGuard\" looktype=\"131\"/>\n"
      "  </monsters>\n"
      "</creatures>\n");

  const size_t creatures_before = cd.getCreatures().size();
  const ClientDataService *const_cd = &cd;
  const auto loaded = MapOtbmLoadService::load(OtbmMapLoadRequest{
      .path = otbm_path, .client_data = const_cd, .scan_map_local_creatures = true});
  require(loaded.success && loaded.map != nullptr, "MapOtbmLoadService failed: " + loaded.error);
  require(cd.getCreatures().size() == creatures_before &&
              cd.getCreatureType("ShadowWraith", false) == nullptr &&
              cd.getCreatureType("LocalGuard", false) == nullptr,
          "P0-1 VIOLATION: MapOtbmLoadService mutated const ClientDataService!");
  require(loaded.sidecars.missing_creatures.size() == 1u &&
              loaded.sidecars.missing_creatures[0].name == "ShadowWraith" &&
              loaded.sidecars.map_local_creatures.size() == 1u &&
              loaded.sidecars.map_local_creatures[0].name == "LocalGuard",
          "SidecarLoadSummary missing expected staged/missing creatures");

  const auto commit = MapSidecarLoader::applySidecarCreatureCommit(*loaded.map, cd, loaded.sidecars);
  const CreatureType *lg = cd.getCreatureType("LocalGuard", false);
  const CreatureType *sw = cd.getCreatureType("ShadowWraith", false);
  require(commit.catalog_mutated && commit.map_local_upserted == 1u &&
              commit.missing_synthesized == 1u && lg && lg->outfit.lookType == 131u &&
              !lg->missing && sw && sw->missing &&
              loaded.map->getTile({6, 5, 7})->getMonster()->outfit.lookType == 131u,
          "Main-thread applySidecarCreatureCommit failed");

  std::cout << "[PASS] Worker const ClientDataService* safety + main-thread commit\n";
}

void testOobExpansionSkipAndRollback() {
  ClientDataService cd;
  initCatalog(cd);
  auto dst_owned = makeTfsMap(64, 64);
  auto *dst_map = dst_owned.get();
  AppLogic::EditorSession session(std::make_unique<MapInstance>(std::move(dst_owned)), 2);

  auto src = makeTfsMap(35000, 35000);
  putGround(*src, cd, {32000, 32000, 7}, 100);

  const auto bounds = MapMergeService::analyzeBounds(*dst_map, *src, {0, 0, 0});
  require(bounds.total_tiles == 1u && bounds.in_bounds_tiles == 0u &&
              bounds.oob_xy_expandable_tiles == 1u && bounds.can_expand_to_fit &&
              bounds.required_width == 32001u && bounds.required_height == 32001u,
          "analyzeBounds failed to compute exact expandable bounds");

  MapMergeService merger;
  MapMergeService::MergeOptions skip_opts;
  skip_opts.expand_to_fit = false;
  const auto skip_res = merger.merge(session, *src, skip_opts, &session.getHistoryManager());
  require(skip_res.success && skip_res.tiles_merged == 0 && skip_res.tiles_skipped == 1 &&
              !session.isModified() && dst_map->getWidth() == 64u && dst_map->getHeight() == 64u,
          "OOB skip must leave target map unmodified and 64x64");

  MapMergeService::MergeOptions expand_opts;
  expand_opts.expand_to_fit = true;
  const auto exp_res = merger.merge(session, *src, expand_opts, &session.getHistoryManager());
  require(exp_res.success && exp_res.tiles_merged == 1 && exp_res.expanded &&
              dst_map->getWidth() == 32001u && dst_map->getHeight() == 32001u &&
              dst_map->getTile({32000, 32000, 7}) != nullptr,
          "OOB expand_to_fit must expand target map and place tile");

  require(!session.undo().empty() && dst_map->getWidth() == 64u &&
              dst_map->getHeight() == 64u && dst_map->getTile({32000, 32000, 7}) == nullptr &&
              !session.redo().empty() && dst_map->getWidth() == 32001u &&
              dst_map->getHeight() == 32001u && dst_map->getTile({32000, 32000, 7}) != nullptr,
          "Undo/Redo of expanding import must restore exact dimensions");

  auto rb_map = makeTfsMap(64, 64);
  HistoryManager hist;
  hist.beginOperation("Expanding Import Rollback", ActionType::ImportMap);
  hist.recordMapSizeBefore(rb_map.get());
  rb_map->setSize(32001u, 32001u);
  hist.recordTileBefore({32000, 32000, 7}, rb_map->getTile({32000, 32000, 7}));
  putGround(*rb_map, cd, {32000, 32000, 7}, 100);
  hist.rollbackOperation(rb_map.get(), &cd.getItemDefinitionStore());
  require(rb_map->getWidth() == 64u && rb_map->getHeight() == 64u &&
              rb_map->getTile({32000, 32000, 7}) == nullptr && !hist.canUndo(),
          "HistoryManager::rollbackOperation must restore exact prior width/height");

  std::cout << "[PASS] OOB expansion, skip, Undo/Redo, and rollbackOperation\n";
}

void testFullFileAndFiveSidecarsRoundTrip() {
  TestHarness::ScopedTempDir tmp("tme_import_full_sidecars");
  ClientDataService cd;
  initCatalog(cd, ItemDataSource::Protobuf);
  const auto codecs = IO::ZoneCodecRegistry::createDefault();

  // Build source Canary map with towns, houses, teleport, waypoint, zones, spawns
  auto src_map = makeCanaryMap(64, 64);
  src_map->addTown(1, "Thais", Position{10, 10, 7});
  src_map->addTown(2, "ConflictTown", Position{11, 11, 7});

  auto h1 = std::make_unique<House>(1);
  h1->name = "Thais Villa";
  h1->town_id = 1;
  h1->entry_position = Position{11, 10, 7};
  h1->rent = 500;
  src_map->addHouse(std::move(h1));

  auto h2 = std::make_unique<House>(2);
  h2->name = "New Cottage";
  h2->town_id = 2;
  h2->entry_position = Position{13, 10, 7};
  src_map->addHouse(std::move(h2));

  Tile *t_house = putGround(*src_map, cd, {10, 10, 7}, 100);
  t_house->setHouseId(1);
  t_house->addFlag(TileFlag::ProtectionZone);
  src_map->addHouseTile(1, {10, 10, 7});

  Tile *t_exit = putGround(*src_map, cd, {11, 10, 7}, 100);
  t_exit->addHouseExitId(1);
  t_exit->setHouseExitBrushId(77u);
  auto tp = std::make_unique<Item>(300);
  tp->setType(cd.getItemTypeByServerId(300));
  tp->setTeleportDestination(Position{15, 15, 7});
  t_exit->addStackedItem(std::move(tp));

  Tile *t_house2 = putGround(*src_map, cd, {12, 10, 7}, 100);
  t_house2->setHouseId(2);
  t_house2->addFlag(TileFlag::ProtectionZone);
  src_map->addHouseTile(2, {12, 10, 7});

  putGround(*src_map, cd, {13, 10, 7}, 100)->addHouseExitId(2);

  src_map->getCanaryZoneStore()->addZone(1, "BossZone"); // ID 1 collides with target's "Arena"!
  src_map->getCanaryZoneStore()->addZone(2, "Arena");    // Matches target's "Arena" (ID 1)!
  src_map->getCanaryZoneStore()->addZoneId({10, 10, 7}, 1);
  src_map->getCanaryZoneStore()->addZoneId({10, 10, 7}, 2);

  src_map->setHouseFile("src-house.xml");
  src_map->setMonsterFile("src-monster.xml");
  src_map->setNpcFile("src-npc.xml");
  src_map->setZoneFile("src-zones.xml");

  const fs::path otbm_path = tmp.path / "src.otbm";
  IO::OtbmWriteOptions wopts;
  wopts.zone_codecs = &codecs;
  wopts.sidecars.house_file = "src-house.xml";
  wopts.sidecars.spawn_monster_file = "src-monster.xml";
  wopts.sidecars.spawn_npc_file = "src-npc.xml";
  wopts.sidecars.zone_file = "src-zones.xml";
  const auto wres = IO::OtbmWriter::write(
      otbm_path, *src_map, OtbmVersion::V5, &cd.getItemDefinitionStore(),
      IO::OtbmConversionMode::None, OtbmWriteTarget::Otbm, nullptr, wopts);
  require(wres.success, "Failed writing Canary source OTBM: " + wres.error);

  require(IO::HouseXmlWriter::write(tmp.path / "src-house.xml", *src_map,
                                    IO::HouseWriteOptions{})
              .success,
          "Failed writing src-house.xml");
  writeTextFile(
      tmp.path / "src-monster.xml",
      "<monsters>\n"
      "  <monster centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"0\">\n"
      "    <monster name=\"Dragon\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"3\"/>\n"
      "  </monster>\n"
      "</monsters>\n");
  writeTextFile(
      tmp.path / "src-npc.xml",
      "<npcs>\n"
      "  <npc centerx=\"12\" centery=\"10\" centerz=\"7\" radius=\"0\">\n"
      "    <npc name=\"Sam\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"2\"/>\n"
      "  </npc>\n"
      "</npcs>\n");
  writeTextFile(
      tmp.path / "src-zones.xml",
      "<zones>\n"
      "  <zone name=\"BossZone\" zoneid=\"1\"/>\n"
      "  <zone name=\"Arena\" zoneid=\"2\"/>\n"
      "</zones>\n");
  // XML waypoint fallback (since OTBM waypoints were empty)
  writeTextFile(
      tmp.path / "src-waypoint.xml",
      "<waypoints>\n"
      "  <waypoint name=\"Depot\" x=\"10\" y=\"10\" z=\"7\"/>\n"
      "</waypoints>\n");

  const auto loaded = MapOtbmLoadService::load(OtbmMapLoadRequest{
      .path = otbm_path,
      .client_data = &cd,
      .zone_codecs = &codecs,
  });
  require(loaded.success && loaded.map != nullptr,
          "Full 5-sidecar load failed: " + loaded.error);
  require(loaded.map->getWaypoints().size() == 1u &&
              loaded.map->getHouses().size() == 2u &&
              loaded.map->getCanaryZoneStore()->getZones().size() == 2u,
          "Sidecars did not all populate source map");

  // Target Canary map with existing Town 1 ("Thais"), Town 2 ("Venore" - conflict!),
  // House 2 ("Existing House" - conflict!), and Zone 1 ("Arena").
  auto dst_owned = makeCanaryMap(128, 128);
  auto *dst_map = dst_owned.get();
  dst_map->addTown(1, "Thais", Position{5, 5, 7});
  dst_map->addTown(2, "Venore", Position{6, 6, 7});
  auto dst_h2 = std::make_unique<House>(2);
  dst_h2->name = "Existing House";
  dst_h2->town_id = 2;
  dst_map->addHouse(std::move(dst_h2));
  dst_map->getCanaryZoneStore()->addZone(1, "Arena");
  // Existing tile at (30, 30, 7) with existing creature to test Merge-mode creature merge
  Tile *existing_spawn_tile = putGround(*dst_map, cd, {30, 30, 7}, 101);
  existing_spawn_tile->setMonster(std::make_unique<Creature>("Orc", 60, 2, false));

  AppLogic::EditorSession session(
      std::make_unique<MapInstance>(std::move(dst_owned)), 3);

  MapMergeService merger;
  MapMergeService::MergeOptions opts;
  opts.offset = Position(20, 20, 0);
  opts.overwrite_existing = false;
  opts.house_mode = ImportBehavior::SmartMerge;
  opts.town_mode = ImportBehavior::SmartMerge;
  opts.spawn_mode = SpawnImportBehavior::Merge;

  const auto res = merger.merge(session, *loaded.map, opts,
                                &session.getHistoryManager());
  require(res.success && res.tiles_merged == 4 && res.towns_merged == 1 &&
              res.houses_merged == 2 && res.waypoints_merged == 1 &&
              res.spawns_merged == 2 && res.creatures_merged == 2 &&
              res.teleports_shifted == 1 && res.zones_merged == 1,
          "Full 5-sidecar merge stats mismatch");

  // Town 1 ("Thais") reused; Town 2 ("ConflictTown") remapped to ID 3 with shifted temple
  require(dst_map->getTown(1)->name == "Thais" &&
              dst_map->getTown(2)->name == "Venore" &&
              dst_map->getTown(3) != nullptr &&
              dst_map->getTown(3)->name == "ConflictTown" &&
              dst_map->getTown(3)->temple_position == Position(31, 31, 7),
          "SmartMerge town remapping / temple shift failed");

  // House 1 kept ID 1 (town 1); House 2 remapped to ID 3 (town 3) with shifted entry
  const House *imported_h1 = dst_map->getHouse(1);
  const House *imported_h2 = dst_map->getHouse(3);
  require(imported_h1 != nullptr && imported_h1->name == "Thais Villa" &&
              imported_h1->town_id == 1u &&
              imported_h1->entry_position == Position(31, 30, 7),
          "SmartMerge House 1 failed");
  require(imported_h2 != nullptr && imported_h2->name == "New Cottage" &&
              imported_h2->town_id == 3u &&
              imported_h2->entry_position == Position(33, 30, 7) &&
              dst_map->getTile({32, 30, 7})->getHouseId() == 3u &&
              dst_map->getTile({33, 30, 7})->hasHouseExit(3u),
          "SmartMerge House 2 conflict remap / exit sync failed");

  // Waypoint shifted by offset
  const auto *wp = dst_map->getWaypointByName("Depot");
  require(wp != nullptr && wp->position == Position(30, 30, 7),
          "Waypoint was not shifted by offset");

  // Teleport destination shifted by offset: (15,15,7) + (20,20,0) = (35,35,7)
  const Tile *tp_tile = dst_map->getTile({31, 30, 7});
  require(tp_tile && tp_tile->getItemCount() == 1u &&
              tp_tile->getItem(0)->getTeleportDestination() != nullptr &&
              *tp_tile->getItem(0)->getTeleportDestination() == Position(35, 35, 7),
          "Teleport destination was not shifted by offset");

  // Spawns & creatures shifted + locked rules enforced (radius >= 1, spawn_time >= 10)
  const Tile *m_tile = dst_map->getTile({30, 30, 7});
  require(m_tile && m_tile->hasSpawn() &&
              m_tile->getSpawn()->position == Position(30, 30, 7) &&
              m_tile->getSpawn()->radius >= Config::Spawn::MIN_RADIUS &&
              m_tile->hasMonster() &&
              m_tile->getMonster()->name == "Orc" &&
              m_tile->getMonster()->alternatives.size() == 1u &&
              m_tile->getMonster()->alternatives[0].name == "Dragon" &&
              m_tile->getMonster()->alternatives[0].spawn_time >=
                  Config::Spawn::MIN_SPAWN_TIME,
          "Merge-mode spawn/creature shifting or locked product rules failed");

  const Tile *n_tile = dst_map->getTile({32, 30, 7});
  require(n_tile && n_tile->hasSpawn() &&
              n_tile->getSpawn()->position == Position(32, 30, 7) &&
              n_tile->getSpawn()->maxFiniteRadius() >= Config::Spawn::MIN_RADIUS &&
              n_tile->hasNpc() && n_tile->getNpc()->x == 32 &&
              n_tile->getNpc()->y == 30 && n_tile->getNpc()->z == 7 &&
              n_tile->getNpc()->spawn_time >= Config::Spawn::MIN_SPAWN_TIME,
          "NPC spawn/creature coordinates or min spawn_time failed");

  // Canary zones name-remapped: Arena -> ID 1, BossZone -> new ID != 1
  const auto *cz = dst_map->getCanaryZoneStore();
  const uint16_t boss_id = cz->findZoneIdByName("BossZone");
  require(boss_id != 0u && boss_id != 1u &&
              cz->hasZoneId({30, 30, 7}, 1u) &&
              cz->hasZoneId({30, 30, 7}, boss_id),
          "Canary zones failed name-remapping without ID collision");

  // Undo + Redo restores exact pre/post state!
  require(!session.undo().empty(), "Undo of full import failed");
  require(dst_map->getTown(3) == nullptr && dst_map->getHouse(1) == nullptr &&
              dst_map->getHouse(3) == nullptr &&
              dst_map->getWaypointByName("Depot") == nullptr &&
              dst_map->getTile({31, 30, 7}) == nullptr &&
              !cz->hasDataAt({30, 30, 7}) &&
              cz->findZoneIdByName("BossZone") == 0u,
          "Undo must restore exact pre-import tiles, towns, houses, waypoints, and zones");
  require(!session.redo().empty(), "Redo of full import failed");
  require(dst_map->getTown(3) != nullptr && dst_map->getHouse(3) != nullptr &&
              dst_map->getWaypointByName("Depot") != nullptr &&
              cz->hasZoneId({30, 30, 7}, boss_id),
          "Redo must re-apply full import state");

  // Verify Merge (reuses existing House 2 & Town 2 by ID) and Insert (always allocates fresh IDs)
  {
    auto m_owned = makeCanaryMap(64, 64);
    auto *m_map = m_owned.get();
    m_map->addTown(2, "Venore", Position{6, 6, 7});
    auto existing_h2 = std::make_unique<House>(2);
    existing_h2->name = "Existing House";
    existing_h2->town_id = 2;
    m_map->addHouse(std::move(existing_h2));
    AppLogic::EditorSession m_sess(std::make_unique<MapInstance>(std::move(m_owned)), 10);
    MapMergeService::MergeOptions m_opts;
    m_opts.overwrite_existing = true;
    m_opts.house_mode = ImportBehavior::Merge;
    m_opts.town_mode = ImportBehavior::Merge;
    require(merger.merge(m_sess, *loaded.map, m_opts).success &&
                m_map->getTown(2)->name == "Venore" &&
                m_map->getHouse(2)->name == "Existing House" &&
                m_map->getTile({12, 10, 7})->getHouseId() == 2u,
            "Merge mode must reuse existing Town/House IDs");

    auto i_owned = makeCanaryMap(64, 64);
    auto *i_map = i_owned.get();
    i_map->addTown(1, "Thais", Position{5, 5, 7});
    auto existing_h1 = std::make_unique<House>(1);
    existing_h1->name = "Thais Villa";
    existing_h1->town_id = 1;
    i_map->addHouse(std::move(existing_h1));
    AppLogic::EditorSession i_sess(std::make_unique<MapInstance>(std::move(i_owned)), 11);
    MapMergeService::MergeOptions i_opts;
    i_opts.overwrite_existing = true;
    i_opts.house_mode = ImportBehavior::Insert;
    i_opts.town_mode = ImportBehavior::Insert;
    require(merger.merge(i_sess, *loaded.map, i_opts).success &&
                i_map->getTowns().size() == 3u && i_map->getHouses().size() == 3u &&
                i_map->getTile({10, 10, 7})->getHouseId() != 1u,
            "Insert mode must always allocate fresh Town/House IDs");
  }

  // DontImport houses must strip house_id, house_exit_ids, AND house_exit_brush_id!
  auto dont_owned = makeCanaryMap(64, 64);
  auto *dont_map = dont_owned.get();
  AppLogic::EditorSession dont_session(std::make_unique<MapInstance>(std::move(dont_owned)), 4);
  MapMergeService::MergeOptions dont_opts;
  dont_opts.overwrite_existing = true;
  dont_opts.house_mode = ImportBehavior::DontImport;
  dont_opts.town_mode = ImportBehavior::DontImport;
  dont_opts.spawn_mode = SpawnImportBehavior::DontImport;
  loaded.map->getTile({11, 10, 7})->setHouseExitBrushId(88u);
  const auto dont_res = merger.merge(dont_session, *loaded.map, dont_opts);
  require(dont_res.success && dont_map->getHouses().empty() && dont_map->getTowns().empty() &&
              dont_map->getTile({10, 10, 7})->getHouseId() == 0u &&
              !dont_map->getTile({11, 10, 7})->isHouseExit() &&
              dont_map->getTile({11, 10, 7})->getHouseExitBrushId() == Core::InvalidBrushId &&
              !dont_map->getTile({10, 10, 7})->hasSpawn() &&
              !dont_map->getTile({10, 10, 7})->hasCreature(),
          "DontImport must strip houses, house_exit_brush_id, towns, and spawns");

  std::cout << "[PASS] Full 5-sidecar round-trip, SmartMerge/Merge/Insert/DontImport, Undo/Redo\n";
}

void testMergeGroundSafetyZonesFluidsAndBudget() {
  ClientDataService cd;
  initCatalog(cd, ItemDataSource::Protobuf);

  // 1. Stacked ground border in source->getItems() must NOT clobber target ground
  //    + flags/optional border/opaque data merge + fluid translation (TFS->Canary)
  auto dst_owned = makeCanaryMap(64, 64);
  auto *dst_map = dst_owned.get();
  Tile *dst_tile = putGround(*dst_map, cd, {5, 5, 7}, 100);
  dst_tile->addFlag(TileFlag::NoLogout);
  dst_map->getCanaryZoneStore()->addZone(1, "KeepZone");
  dst_map->getCanaryZoneStore()->addZoneId({6, 6, 7}, 1);

  auto src_tfs = makeTfsMap(64, 64);
  Tile *src_tile = putGround(*src_tfs, cd, {5, 5, 7}, 101);
  auto stacked_border = std::make_unique<Item>(500);
  stacked_border->setType(cd.getItemTypeByServerId(500));
  src_tile->addStackedItem(std::move(stacked_border));
  auto blood_flask = std::make_unique<Item>(400, LIQUID_BLOOD);
  blood_flask->setType(cd.getItemTypeByServerId(400));
  src_tile->addStackedItem(std::move(blood_flask));
  src_tile->addFlag(TileFlag::ProtectionZone);
  src_tile->setOptionalBorder(true);
  auto opaque = std::make_unique<InvalidZoneState>();
  opaque->unknownMapFlags = 0x8000u;
  src_tile->setOpaqueData(std::move(opaque));
  putGround(*src_tfs, cd, {6, 6, 7}, 101);

  AppLogic::EditorSession session(std::make_unique<MapInstance>(std::move(dst_owned)), 5);
  MapMergeService merger;

  MapMergeService::MergeOptions merge_opts;
  merge_opts.overwrite_existing = false;
  merge_opts.translate_fluids = true;
  const auto mres = merger.merge(session, *src_tfs, merge_opts, &session.getHistoryManager());
  require(mres.success && mres.fluids_translated == 1, "Merge should translate TFS blood fluid to Canary");
  const Tile *merged_t = dst_map->getTile({5, 5, 7});
  require(merged_t->getGround()->getServerId() == 100u && merged_t->getItemCount() == 2u &&
              merged_t->getItem(0)->getServerId() == 500u &&
              merged_t->getItem(1)->getSubtype() == SequentialFluids::kBlood &&
              merged_t->hasFlag(TileFlag::NoLogout) && merged_t->hasFlag(TileFlag::ProtectionZone) &&
              merged_t->hasOptionalBorder() && merged_t->getOpaqueData() != nullptr &&
              merged_t->getOpaqueData()->unknownMapFlags == 0x8000u,
          "Merge mode must preserve target ground via addStackedItem, merge metadata, and translate fluids");

  // 2. Overwrite clears target zones even when source has NO zone store!
  MapMergeService::MergeOptions ov_opts;
  ov_opts.overwrite_existing = true;
  require(merger.merge(session, *src_tfs, ov_opts, &session.getHistoryManager()).success &&
              !dst_map->getCanaryZoneStore()->hasDataAt({6, 6, 7}),
          "Overwrite mode must clear target zones even when source has no zone store");

  // 3. Over-budget (> max_undo_tiles) clears HistoryManager & sets history_cleared
  require(session.canUndo(), "Precondition: history must have entries before over-budget test");
  auto big_src = makeCanaryMap(64, 64);
  for (int x = 0; x < 5; ++x) putGround(*big_src, cd, {x, 20, 7}, 100);
  MapMergeService::MergeOptions budget_opts;
  budget_opts.max_undo_tiles = 2u;
  const auto bres = merger.merge(session, *big_src, budget_opts, &session.getHistoryManager());
  require(bres.success && bres.tiles_merged == 5 && bres.history_cleared && !session.canUndo(),
          "Over-budget merge must call history.clear() and set history_cleared=true");

  std::cout << "[PASS] Ground safety, overwrite zone clearing, fluids & undo budget\n";
}

void testControllerGuardsBackupAndSync() {
  TestHarness::ScopedTempDir tmp("tme_import_ctrl");
  ClientDataService otb_cd;
  initCatalog(otb_cd, ItemDataSource::OTB);
  const auto codecs = IO::ZoneCodecRegistry::createDefault();

  auto canary_src = makeCanaryMap(256, 256);
  putGround(*canary_src, otb_cd, {200, 200, 7}, 100);
  const fs::path canary_path = tmp.path / "canary_oob.otbm";
  require(IO::OtbmWriter::write(canary_path, *canary_src, OtbmVersion::V5,
                                &otb_cd.getItemDefinitionStore()).success,
          "Failed to write canary_oob.otbm");

  auto tfs_src = makeTfsMap(256, 256);
  putGround(*tfs_src, otb_cd, {200, 200, 7}, 100);
  const fs::path tfs_oob_path = tmp.path / "tfs_oob.otbm";
  require(IO::OtbmWriter::write(tfs_oob_path, *tfs_src, OtbmVersion::V3,
                                &otb_cd.getItemDefinitionStore()).success,
          "Failed to write tfs_oob.otbm");

  const fs::path corrupt_path = tmp.path / "corrupt.otbm";
  writeTextFile(corrupt_path, "NOT_A_VALID_OTBM");

  AppLogic::MapTabManager tabs;
  auto dst = makeTfsMap(64, 64);
  putGround(*dst, otb_cd, {5, 5, 7}, 100);
  tabs.openMap(std::move(dst), tmp.path / "target_map.otbm");
  auto *session = tabs.getActiveSession();
  session->getSelectionService().selectTile(session->getMap(), {5, 5, 7});
  require(!session->getSelectionService().isEmpty(), "Selection must be populated before import");

  Services::UserFeedback::FeedbackService feedback;
  Presentation::ImportMapController ctrl;
  AppLogic::OperationCoordinator op_coord;

  // 1. Corrupt OTBM with open dialog keeps dialog open + populates inline error (P1-10)
  {
    UI::ImportMapDialog dlg;
    dlg.show();
    UI::ImportMapDialog::ImportOptions bad_opts;
    bad_opts.source_path = corrupt_path;
    ctrl.startImport({.tab_manager = &tabs,
                      .client_data = &otb_cd,
                      .zone_codecs = &codecs,
                      .dialog = &dlg,
                      .feedback = &feedback,
                      .operation_runner = &op_coord},
                     bad_opts);
    require(!op_coord.isRunning() && dlg.isOpen() && !dlg.getInlineError().empty(),
            "P1-10: Corrupt OTBM header error must keep ImportMapDialog open with inline error");
  }

  // 2. Corrupt OTBM without dialog posts AlertRequest
  {
    UI::ImportMapDialog::ImportOptions bad_opts;
    bad_opts.source_path = corrupt_path;
    ctrl.startImport({.tab_manager = &tabs,
                      .client_data = &otb_cd,
                      .zone_codecs = &codecs,
                      .feedback = &feedback,
                      .operation_runner = &op_coord},
                     bad_opts);
    drainCoordinator(op_coord);
    const auto err_modal = feedback.frontModal();
    require(err_modal != nullptr && err_modal->title == "Import Map Failed",
            "Corrupt OTBM must surface explicit error feedback");
    feedback.escapeFrontModal();
  }

  // 3. OTB <-> Protobuf is a HARD BLOCK on header BEFORE full parse (P1-11 + V5)
  {
    UI::ImportMapDialog::ImportOptions mismatch_opts;
    mismatch_opts.source_path = canary_path;
    ctrl.startImport({.tab_manager = &tabs,
                      .client_data = &otb_cd,
                      .zone_codecs = &codecs,
                      .feedback = &feedback,
                      .operation_runner = &op_coord},
                     mismatch_opts);
    require(!op_coord.isRunning(),
            "P1-11: OTB<->Protobuf mismatch must hard-block on header BEFORE launching Phase 1 parse");
    const auto mismatch_modal = feedback.frontModal();
    require(mismatch_modal != nullptr &&
                mismatch_modal->kind == Services::UserFeedback::ModalKind::Alert &&
                mismatch_modal->title == "ID-Space Format Mismatch" &&
                mismatch_modal->options.empty(),
            "P1-11/V5: OTB<->Protobuf mismatch must be a hard AlertRequest with NO 'Import Anyway'");
    feedback.resolveFrontAlert();
    require(session->getMap()->getTile({200, 200, 7}) == nullptr,
            "Blocked OTB<->Protobuf import must not modify target map");
  }

  // 4. Direct detectIdSpaceMismatch checks: OTB 2.0/3.0 (minor=0) & post-read tile zones (P1-11)
  {
    ClientDataService canary_cd;
    initCatalog(canary_cd, ItemDataSource::Protobuf);
    auto canary_target = makeCanaryMap(64, 64);

    IO::OtbmResult otb30_hdr;
    otb30_hdr.success = true;
    otb30_hdr.version.otbm_version = toRawOtbmVersion(OtbmVersion::V3);
    otb30_hdr.version.raw_version = otb30_hdr.version.otbm_version;
    otb30_hdr.version.client_version_major = 3u;
    otb30_hdr.version.client_version_minor = 0u;
    const auto mm30 = Presentation::ImportMapController::detectIdSpaceMismatch(
        *canary_target, &canary_cd, tmp.path / "otb30.otbm", otb30_hdr, &codecs);
    require(mm30.mismatch,
            "P1-11: OTB 3.0 header (minor=0) into Protobuf target must trigger hard block");

    IO::OtbmResult tfs_zone_hdr;
    tfs_zone_hdr.success = true;
    tfs_zone_hdr.version.otbm_version = toRawOtbmVersion(OtbmVersion::V3);
    tfs_zone_hdr.saw_tfs_tile_zones = true;
    const auto mm_tfs_z = Presentation::ImportMapController::detectIdSpaceMismatch(
        *canary_target, &canary_cd, tmp.path / "tfs_z.otbm", tfs_zone_hdr, &codecs);
    require(mm_tfs_z.mismatch,
            "P1-11: Post-read saw_tfs_tile_zones into Protobuf target must trigger hard block");

    IO::OtbmResult canary_zone_hdr;
    canary_zone_hdr.success = true;
    canary_zone_hdr.version.otbm_version = toRawOtbmVersion(OtbmVersion::V3);
    canary_zone_hdr.version.client_version_major = 3u;
    canary_zone_hdr.version.client_version_minor = 57u;
    canary_zone_hdr.saw_canary_tile_zones = true;
    const auto mm_can_z = Presentation::ImportMapController::detectIdSpaceMismatch(
        *session->getMap(), &otb_cd, tmp.path / "can_z.otbm", canary_zone_hdr, &codecs);
    require(mm_can_z.mismatch,
            "P1-11: Post-read saw_canary_tile_zones into OTB target must trigger hard block");
  }

  // 5. Same-family TFS OOB import with async backup snapshot chained into MapMergeTask (P1-4)
  UI::ImportMapDialog::ImportOptions oob_opts;
  oob_opts.source_path = tfs_oob_path;
  oob_opts.create_backup_snapshot = true;
  ctrl.startImport({.tab_manager = &tabs,
                    .client_data = &otb_cd,
                    .zone_codecs = &codecs,
                    .feedback = &feedback,
                    .operation_runner = &op_coord,
                    .backup_fallback_dir = tmp.path},
                   oob_opts);
  drainCoordinator(op_coord);

  const auto oob_modal = feedback.frontModal();
  require(oob_modal != nullptr && oob_modal->title == "Imported Tiles Out of Bounds" &&
              oob_modal->options.size() == 3u && oob_modal->options[0].label == "Expand Map" &&
              oob_modal->options[1].label == "Skip Out-of-Bounds" &&
              oob_modal->options[2].label == "Cancel",
          "OOB import must prompt [Expand Map] [Skip Out-of-Bounds] [Cancel]");
  feedback.resolveFrontChoice(0u);
  require(op_coord.isRunning(),
          "P1-4: create_backup_snapshot must run asynchronously via OperationCoordinator");
  drainCoordinator(op_coord);

  require(session->getMap()->getWidth() == 201u && session->getMap()->getHeight() == 201u &&
              session->getMap()->getTile({200, 200, 7}) != nullptr &&
              session->getSelectionService().isEmpty(),
          "Expand Map must resize target, merge tile, and clear stale selection");

  bool found_snapshot = false;
  for (const auto &entry : fs::directory_iterator(tmp.path)) {
    const std::string fname = Utils::fromUtf8Path(entry.path().filename());
    if (fname.find("_import_map_") != std::string::npos && entry.path().extension() == ".otbm") {
      found_snapshot = true;
      break;
    }
  }
  require(found_snapshot, "create_backup_snapshot must write *_import_map_*.otbm snapshot");
  std::cout << "[PASS] Controller hard ID-space block, OOB prompt, async backup & session sync\n";
}

void testZonelessTargetZoneAdoption() {
  ClientDataService cd;
  initCatalog(cd, ItemDataSource::Protobuf);
  MapMergeService merger;

  // 1. Canary zoned source -> zoneless Canary target (P0-16)
  {
    auto src = makeCanaryMap(64, 64);
    putGround(*src, cd, {10, 10, 7}, 100);
    src->getCanaryZoneStore()->addZone(1, "BossZone");
    src->getCanaryZoneStore()->addZoneId({10, 10, 7}, 1);

    auto dst_owned = std::make_unique<ChunkedMap>();
    dst_owned->createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
    MapFormatProfile zoneless_canary;
    zoneless_canary.server_family = ServerFamily::Canary;
    zoneless_canary.otbm_version = OtbmVersion::V5;
    zoneless_canary.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
    zoneless_canary.spawn_codec_id = std::string(SpawnCodecs::kCanarySplit);
    zoneless_canary.zone_system_id.clear();
    zoneless_canary.fluid_mapping = FluidMapping::Canary;
    dst_owned->setFormatProfile(zoneless_canary);
    dst_owned->setZoneStore(nullptr);
    auto *dst_map = dst_owned.get();

    AppLogic::EditorSession sess(std::make_unique<MapInstance>(std::move(dst_owned)), 20);
    const auto res = merger.merge(sess, *src, {}, &sess.getHistoryManager());
    require(res.success && res.zones_merged == 1 &&
                dst_map->getFormatProfile().zone_system_id == ZoneSystems::kCanary &&
                dst_map->getCanaryZoneStore() != nullptr &&
                dst_map->getCanaryZoneStore()->findZoneIdByName("BossZone") != 0u &&
                dst_map->getCanaryZoneStore()->hasDataAt({10, 10, 7}),
            "P0-16: Importing Canary zones into zoneless Canary target must adopt zone store");

    require(!sess.undo().empty() &&
                dst_map->getFormatProfile().zone_system_id.empty() &&
                dst_map->getZoneStore() == nullptr &&
                dst_map->getCanaryZoneStore() == nullptr,
            "P0-16: Undo must revert Canary zone adoption & reset zone_store_ to nullptr");
    require(!sess.redo().empty() &&
                dst_map->getFormatProfile().zone_system_id == ZoneSystems::kCanary &&
                dst_map->getCanaryZoneStore() != nullptr &&
                dst_map->getCanaryZoneStore()->hasDataAt({10, 10, 7}),
            "P0-16: Redo must re-apply Canary zone adoption & tile assignments");
  }

  // 2. TFS zoned source -> zoneless TFS target (P0-16)
  {
    ClientDataService tfs_cd;
    initCatalog(tfs_cd, ItemDataSource::OTB);

    auto src = makeTfsMap(64, 64);
    MapFormatProfile tfs_zoned = resolveDefaultProfileForFamily(ServerFamily::Tfs);
    tfs_zoned.zone_system_id = std::string(ZoneSystems::kTfs);
    src->setFormatProfile(tfs_zoned);
    src->setZoneStore(std::make_unique<TfsZoneStore>());
    putGround(*src, tfs_cd, {5, 5, 7}, 100);
    src->getTfsZoneStore()->addZoneId({5, 5, 7}, 42u);

    auto dst_owned = makeTfsMap(64, 64);
    dst_owned->setFormatProfile(resolveDefaultProfileForFamily(ServerFamily::Tfs));
    dst_owned->setZoneStore(nullptr);
    auto *dst_map = dst_owned.get();

    AppLogic::EditorSession sess(std::make_unique<MapInstance>(std::move(dst_owned)), 21);
    const auto res = merger.merge(sess, *src, {}, &sess.getHistoryManager());
    require(res.success && res.zones_merged == 1 &&
                dst_map->getFormatProfile().zone_system_id == ZoneSystems::kTfs &&
                dst_map->getTfsZoneStore() != nullptr &&
                dst_map->getTfsZoneStore()->hasZoneId({5, 5, 7}, 42u),
            "P0-16: Importing TFS zones into zoneless TFS target must adopt TfsZoneStore");

    require(!sess.undo().empty() &&
                dst_map->getFormatProfile().zone_system_id.empty() &&
                dst_map->getZoneStore() == nullptr &&
                dst_map->getTfsZoneStore() == nullptr,
            "P0-16: Undo must revert TFS zone adoption & reset zone_store_ to nullptr");
    require(!sess.redo().empty() &&
                dst_map->getFormatProfile().zone_system_id == ZoneSystems::kTfs &&
                dst_map->getTfsZoneStore() != nullptr &&
                dst_map->getTfsZoneStore()->hasZoneId({5, 5, 7}, 42u),
            "P0-16: Redo must re-apply TFS zone adoption & tile assignments");
  }

  // 3. OOB zoned imports (both all-OOB and partial-OOB where only zoned tiles
  //    fall OOB) must NOT mutate target's zone_system_id or zone_store.
  {
    auto makeZonelessCanaryTarget = []() {
      auto dst_owned = std::make_unique<ChunkedMap>();
      dst_owned->createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
      MapFormatProfile zoneless_canary;
      zoneless_canary.server_family = ServerFamily::Canary;
      zoneless_canary.otbm_version = OtbmVersion::V5;
      zoneless_canary.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
      zoneless_canary.spawn_codec_id = std::string(SpawnCodecs::kCanarySplit);
      zoneless_canary.zone_system_id.clear();
      zoneless_canary.fluid_mapping = FluidMapping::Canary;
      dst_owned->setFormatProfile(zoneless_canary);
      dst_owned->setZoneStore(nullptr);
      return dst_owned;
    };

    // 3a. All-OOB zoned import
    auto src_all_oob = makeCanaryMap(256, 256);
    putGround(*src_all_oob, cd, {200, 200, 7}, 100);
    src_all_oob->getCanaryZoneStore()->addZone(1, "OobZone");
    src_all_oob->getCanaryZoneStore()->addZoneId({200, 200, 7}, 1);

    auto dst_oob_owned = makeZonelessCanaryTarget();
    auto *dst_oob = dst_oob_owned.get();
    AppLogic::EditorSession oob_sess(
        std::make_unique<MapInstance>(std::move(dst_oob_owned)), 22);
    const auto oob_res =
        merger.merge(oob_sess, *src_all_oob, {}, &oob_sess.getHistoryManager());
    require(oob_res.success && oob_res.tiles_merged == 0 &&
                oob_res.tiles_skipped == 1 && oob_res.zones_merged == 0 &&
                dst_oob->getFormatProfile().zone_system_id.empty() &&
                dst_oob->getZoneStore() == nullptr && !oob_sess.isModified(),
            "All-OOB zoned import must not mutate target zone_system_id or zone_store");

    // 3b. Mixed source: unzoned in-bounds tile + zoned OOB tile (exercises
    //     prepareMergeEntitiesAndZones + finalizeMergeExitsAndZones)
    auto src_mixed = makeCanaryMap(256, 256);
    putGround(*src_mixed, cd, {10, 10, 7}, 100);  // in-bounds, no zone
    putGround(*src_mixed, cd, {200, 200, 7}, 100); // OOB, zoned
    src_mixed->getCanaryZoneStore()->addZone(1, "OobOnlyZone");
    src_mixed->getCanaryZoneStore()->addZoneId({200, 200, 7}, 1);

    auto dst_mixed_owned = makeZonelessCanaryTarget();
    auto *dst_mixed = dst_mixed_owned.get();
    AppLogic::EditorSession mixed_sess(
        std::make_unique<MapInstance>(std::move(dst_mixed_owned)), 23);
    const auto mixed_res =
        merger.merge(mixed_sess, *src_mixed, {}, &mixed_sess.getHistoryManager());
    require(mixed_res.success && mixed_res.tiles_merged == 1 &&
                mixed_res.tiles_skipped == 1 && mixed_res.zones_merged == 0 &&
                dst_mixed->getFormatProfile().zone_system_id.empty() &&
                dst_mixed->getZoneStore() == nullptr,
            "Zoned import whose zoned tiles are all OOB must not adopt zone_system_id or zone_store");
  }

  std::cout << "[PASS] P0-16 Canary & TFS zone import into zoneless target maps\n";
}

void testSidecarSpawnWarningsAndCrossFamilyFluidDetection() {
  TestHarness::ScopedTempDir tmp("tme_import_p1_1_p1_5");
  const auto codecs = IO::ZoneCodecRegistry::createDefault();

  // P1-1: MapSidecarLoader propagates SpawnXmlReader warnings on unified AND split spawns
  {
    ClientDataService tfs_cd;
    initCatalog(tfs_cd, ItemDataSource::OTB);
    auto map = makeTfsMap(32, 32);
    map->setFormatProfile(resolveDefaultProfileForFamily(ServerFamily::Tfs));
    putGround(*map, tfs_cd, {5, 5, 7}, 100);
    map->setSpawnFile("warn-spawn.xml");
    writeTextFile(
        tmp.path / "warn-spawn.xml",
        "<spawns>\n"
        "  <spawn centerx=\"5\" centery=\"5\" centerz=\"7\" radius=\"0\">\n"
        "    <monster name=\"Rat\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"2\"/>\n"
        "    <monster name=\"Ghost\" x=\"4\" y=\"0\" z=\"7\" spawntime=\"60\"/>\n"
        "  </spawn>\n"
        "</spawns>\n");
    std::vector<std::string> warnings;
    (void)MapSidecarLoader::loadAll(
        tmp.path / "warn.otbm", *map,
        SidecarLoadOptions{.zone_codecs = &codecs, .client_data = &tfs_cd},
        warnings);
    require(!warnings.empty(),
            "P1-1: MapSidecarLoader must propagate SpawnXmlReader warnings on unified spawn load");
  }
  {
    ClientDataService can_cd;
    initCatalog(can_cd, ItemDataSource::Protobuf);
    auto map = makeCanaryMap(32, 32);
    putGround(*map, can_cd, {5, 5, 7}, 100);
    map->setMonsterFile("split-monster.xml");
    map->setNpcFile("split-npc.xml");
    writeTextFile(
        tmp.path / "split-monster.xml",
        "<monsters>\n"
        "  <monster centerx=\"5\" centery=\"5\" centerz=\"7\" radius=\"0\">\n"
        "    <monster name=\"Demon\" x=\"3\" y=\"0\" z=\"7\" spawntime=\"2\"/>\n"
        "  </monster>\n"
        "</monsters>\n");
    writeTextFile(
        tmp.path / "split-npc.xml",
        "<npcs>\n"
        "  <npc centerx=\"5\" centery=\"5\" centerz=\"7\" radius=\"0\">\n"
        "    <npc name=\"Sam\" x=\"3\" y=\"0\" z=\"7\" spawntime=\"2\"/>\n"
        "  </npc>\n"
        "</npcs>\n");
    std::vector<std::string> warnings;
    (void)MapSidecarLoader::loadAll(
        tmp.path / "split.otbm", *map,
        SidecarLoadOptions{.zone_codecs = &codecs, .client_data = &can_cd},
        warnings);
    require(warnings.size() >= 2u,
            "P1-1: MapSidecarLoader must propagate SpawnXmlReader warnings on split monster+NPC loads");
  }

  // P1-5: Cross-family TFS map without -spawn.xml loaded with detect_format_from_file_only
  // inside a Canary workspace retains FluidMapping::Tfs and translates fluids into Canary.
  {
    ClientDataService canary_cd;
    initCatalog(canary_cd, ItemDataSource::Protobuf);

    auto tfs_src = makeTfsMap(32, 32);
    Tile *t = putGround(*tfs_src, canary_cd, {8, 8, 7}, 100);
    auto blood = std::make_unique<Item>(400, LIQUID_BLOOD);
    blood->setType(canary_cd.getItemTypeByServerId(400));
    t->addStackedItem(std::move(blood));

    const fs::path tfs_no_spawn = tmp.path / "tfs_no_spawn.otbm";
    require(IO::OtbmWriter::write(tfs_no_spawn, *tfs_src, OtbmVersion::V3,
                                  &canary_cd.getItemDefinitionStore()).success,
            "Failed writing tfs_no_spawn.otbm");

    const auto loaded = MapOtbmLoadService::load(OtbmMapLoadRequest{
        .path = tfs_no_spawn,
        .client_data = &canary_cd,
        .zone_codecs = &codecs,
        .detect_format_from_file_only = true,
    });
    require(loaded.success && loaded.map != nullptr &&
                loaded.map->getFormatProfile().server_family == ServerFamily::Tfs &&
                loaded.map->getFormatProfile().fluid_mapping == FluidMapping::Tfs,
            "P1-5: detect_format_from_file_only must prevent Canary client_data from contaminating TFS source profile");

    auto dst_owned = makeCanaryMap(32, 32);
    auto *dst_map = dst_owned.get();
    AppLogic::EditorSession sess(std::make_unique<MapInstance>(std::move(dst_owned)), 22);
    MapMergeService merger;
    const auto mres = merger.merge(sess, *loaded.map, {});
    require(mres.success && mres.fluids_translated == 1 &&
                dst_map->getTile({8, 8, 7}) != nullptr &&
                dst_map->getTile({8, 8, 7})->getItemCount() == 1u &&
                dst_map->getTile({8, 8, 7})->getItem(0)->getSubtype() ==
                    SequentialFluids::kBlood,
            "P1-5: TFS->Canary fluid translation must convert LIQUID_BLOOD to SequentialFluids::kBlood");
  }

  std::cout << "[PASS] P1-1 sidecar spawn warnings & P1-5 file-only cross-family fluid translation\n";
}

void testSmartMergeCollisionsTownPreservationTeleportsAndSpawnRules() {
  ClientDataService cd;
  initCatalog(cd, ItemDataSource::OTB);
  MapMergeService merger;

  // P1-6: town_mode == DontImport leaves imported houses with town_id == 0 (RME Redux parity)
  {
    auto dst_owned = makeTfsMap(64, 64);
    auto *dst_map = dst_owned.get();
    dst_map->addTown(1, "Thais", {5, 5, 7});
    auto existing_h1 = std::make_unique<House>(1);
    existing_h1->name = "Thais Villa";
    existing_h1->town_id = 1;
    dst_map->addHouse(std::move(existing_h1));

    auto src = makeTfsMap(64, 64);
    auto sh1 = std::make_unique<House>(1);
    sh1->name = "Thais Villa";
    sh1->town_id = 1;
    src->addHouse(std::move(sh1));
    auto *t1 = putGround(*src, cd, {10, 10, 7}, 100);
    t1->setHouseId(1);
    src->addHouseTile(1, {10, 10, 7});

    auto sh2 = std::make_unique<House>(2);
    sh2->name = "Thais Loft";
    sh2->town_id = 1;
    src->addHouse(std::move(sh2));
    auto *t2 = putGround(*src, cd, {11, 10, 7}, 100);
    t2->setHouseId(2);
    src->addHouseTile(2, {11, 10, 7});

    auto sh3 = std::make_unique<House>(3);
    sh3->name = "Unknown Town Hut";
    sh3->town_id = 99;
    src->addHouse(std::move(sh3));
    auto *t3 = putGround(*src, cd, {12, 10, 7}, 100);
    t3->setHouseId(3);
    src->addHouseTile(3, {12, 10, 7});

    AppLogic::EditorSession sess(std::make_unique<MapInstance>(std::move(dst_owned)), 30);
    MapMergeService::MergeOptions opts;
    opts.town_mode = ImportBehavior::DontImport;
    opts.house_mode = ImportBehavior::SmartMerge;
    const auto res = merger.merge(sess, *src, opts);
    // House 1 collides on ID=1 with different mapped_town_id (0 vs 1) -> remapped to ID 4;
    // House 2 and House 3 keep IDs 2 and 3 with town_id == 0 (never borrowing target town 1).
    require(res.success && res.houses_merged == 3 &&
                dst_map->getHouses().size() == 4u &&
                dst_map->getHouse(1)->town_id == 1u &&
                dst_map->getHouse(2) != nullptr && dst_map->getHouse(2)->town_id == 0u &&
                dst_map->getHouse(3) != nullptr && dst_map->getHouse(3)->town_id == 0u &&
                dst_map->getHouse(4) != nullptr && dst_map->getHouse(4)->town_id == 0u,
            "P1-6: town_mode=DontImport must set town_id=0 on imported houses even when target has matching town ID");
  }

  // P1-7: SmartMerge never self-collides or merges distinct source towns/houses
  {
    auto dst_owned = makeTfsMap(64, 64);
    auto *dst_map = dst_owned.get();
    dst_map->addTown(1, "TargetCity", {5, 5, 7});
    auto th1 = std::make_unique<House>(1);
    th1->name = "Target Villa";
    th1->town_id = 1;
    dst_map->addHouse(std::move(th1));

    auto src = makeTfsMap(64, 64);
    src->addTown(1, "Alpha", {6, 6, 7});
    src->addTown(2, "Alpha", {7, 7, 7});
    auto sh1 = std::make_unique<House>(1);
    sh1->name = "AlphaHouse";
    sh1->town_id = 1;
    src->addHouse(std::move(sh1));
    auto *st1 = putGround(*src, cd, {10, 10, 7}, 100);
    st1->setHouseId(1);
    src->addHouseTile(1, {10, 10, 7});

    auto sh2 = std::make_unique<House>(2);
    sh2->name = "AlphaHouse";
    sh2->town_id = 2;
    src->addHouse(std::move(sh2));
    auto *st2 = putGround(*src, cd, {11, 10, 7}, 100);
    st2->setHouseId(2);
    src->addHouseTile(2, {11, 10, 7});

    AppLogic::EditorSession sess(std::make_unique<MapInstance>(std::move(dst_owned)), 31);
    const auto res = merger.merge(sess, *src, {});
    require(res.success && dst_map->getTowns().size() == 3u &&
                dst_map->getTown(1)->name == "TargetCity" &&
                dst_map->getTown(2) != nullptr && dst_map->getTown(2)->name == "Alpha" &&
                dst_map->getTown(3) != nullptr && dst_map->getTown(3)->name == "Alpha" &&
                dst_map->getHouses().size() == 3u &&
                dst_map->getHouse(1)->name == "Target Villa" &&
                dst_map->getHouse(2) != nullptr && dst_map->getHouse(2)->name == "AlphaHouse" &&
                dst_map->getHouse(3) != nullptr && dst_map->getHouse(3)->name == "AlphaHouse",
            "P1-7: SmartMerge must snapshot pre-existing IDs and reserve non-conflicting source IDs");
  }

  // P1-8: OOB teleport destinations must be cleared (both shifted AND at offset {0,0,0})
  {
    auto dst_owned = makeTfsMap(64, 64);
    auto *dst_map = dst_owned.get();
    auto src = makeTfsMap(64, 64);
    Tile *t = putGround(*src, cd, {20, 20, 7}, 100);
    auto tp_oob_xy = std::make_unique<Item>(300);
    tp_oob_xy->setType(cd.getItemTypeByServerId(300));
    tp_oob_xy->setTeleportDestination(Position{5, 5, 7});
    t->addStackedItem(std::move(tp_oob_xy));

    AppLogic::EditorSession sess(std::make_unique<MapInstance>(std::move(dst_owned)), 32);
    MapMergeService::MergeOptions opts;
    opts.offset = Position{-10, 0, 0};
    const auto res = merger.merge(sess, *src, opts);
    const Tile *merged = dst_map->getTile({10, 20, 7});
    require(res.success && merged && merged->getItemCount() == 1u &&
                merged->getItem(0)->getTeleportDestination() == nullptr,
            "P1-8: Out-of-bounds shifted teleport destination must be cleared");

    // Zero offset with OOB teleport destination (> target 64x64) must also be cleared
    auto src0 = makeTfsMap(256, 256);
    Tile *t0 = putGround(*src0, cd, {22, 20, 7}, 100);
    auto tp_oob_zero = std::make_unique<Item>(300);
    tp_oob_zero->setType(cd.getItemTypeByServerId(300));
    tp_oob_zero->setTeleportDestination(Position{200, 200, 7});
    t0->addStackedItem(std::move(tp_oob_zero));
    const auto res0 = merger.merge(sess, *src0, {});
    const Tile *merged0 = dst_map->getTile({22, 20, 7});
    require(res0.success && merged0 && merged0->getItemCount() == 1u &&
                merged0->getItem(0)->getTeleportDestination() == nullptr,
            "P1-8: Out-of-bounds teleport destination at offset (0,0,0) must be cleared");
  }

  // P2-1: NPC-only spawn normalizes npc_radius (not radius) & Canary auto-splits mixed spawns
  {
    ClientDataService can_cd;
    initCatalog(can_cd, ItemDataSource::Protobuf);
    auto dst_owned = makeCanaryMap(64, 64);
    auto *dst_map = dst_owned.get();
    Tile *existing = putGround(*dst_map, can_cd, {10, 10, 7}, 100);
    existing->setSpawn(std::make_unique<Spawn>(Position{10, 10, 7}, 3, SpawnKind::Monster, 0));
    existing->setMonster(std::make_unique<Creature>("Dragon", 60, 0, false));

    auto src = makeCanaryMap(64, 64);
    Tile *st_npc = putGround(*src, can_cd, {10, 10, 7}, 100);
    st_npc->setSpawn(std::make_unique<Spawn>(Position{10, 10, 7}, 0, SpawnKind::Npc, 0));
    st_npc->setNpc(std::make_unique<Creature>("Sam", 60, 0, true));

    Tile *st_pure_npc = putGround(*src, can_cd, {20, 20, 7}, 100);
    st_pure_npc->setSpawn(std::make_unique<Spawn>(Position{20, 20, 7}, 0, SpawnKind::Npc, 0));
    st_pure_npc->setNpc(std::make_unique<Creature>("Eremo", 60, 0, true));

    AppLogic::EditorSession sess(std::make_unique<MapInstance>(std::move(dst_owned)), 33);
    const auto res = merger.merge(sess, *src, {}, &sess.getHistoryManager());
    const Spawn *pure_npc_sp = dst_map->getTile({20, 20, 7})->getSpawn();
    const Spawn *center_sp = dst_map->getTile({10, 10, 7})->getSpawn();
    require(res.success && pure_npc_sp && pure_npc_sp->isNpcOnly() &&
                pure_npc_sp->npc_radius == Config::Spawn::MIN_RADIUS &&
                pure_npc_sp->radius == 0,
            "P2-1: NPC-only spawn with 0 radius must normalize npc_radius to MIN_RADIUS");
    require(center_sp && center_sp->isMonsterOnly() && !res.warnings.empty(),
            "P2-1: Canary merge must auto-split mixed Monster+NPC spawn and emit warning");
  }

  // P2-2: reuse_existing preserves valid existing exit & adopts exit when unset (with undo)
  {
    auto dst_owned = makeTfsMap(64, 64);
    auto *dst_map = dst_owned.get();
    putGround(*dst_map, cd, {10, 10, 7}, 100);
    putGround(*dst_map, cd, {12, 10, 7}, 100);

    // House 1 already has a valid exit -> must NOT be overwritten
    auto dh1 = std::make_unique<House>(1);
    dh1->name = "ExitPreserved";
    dh1->entry_position = Position{10, 10, 7};
    dst_map->addHouse(std::move(dh1));

    // House 2 has unset exit -> must adopt incoming exit and support Undo
    auto dh2 = std::make_unique<House>(2);
    dh2->name = "ExitAdopted";
    dst_map->addHouse(std::move(dh2));

    auto src = makeTfsMap(64, 64); // 0 tiles!
    auto sh1 = std::make_unique<House>(1);
    sh1->name = "ExitPreserved";
    sh1->entry_position = Position{12, 10, 7};
    src->addHouse(std::move(sh1));
    auto sh2 = std::make_unique<House>(2);
    sh2->name = "ExitAdopted";
    sh2->entry_position = Position{12, 10, 7};
    src->addHouse(std::move(sh2));

    AppLogic::EditorSession sess(std::make_unique<MapInstance>(std::move(dst_owned)), 34);
    const auto res = merger.merge(sess, *src, {}, &sess.getHistoryManager());
    require(res.success && res.tiles_merged == 0 && res.house_exits_updated == 1 &&
                res.hasMutations() && sess.isModified() && sess.canUndo() &&
                dst_map->getHouse(1)->entry_position == Position(10, 10, 7) &&
                dst_map->getHouse(2)->entry_position == Position(12, 10, 7),
            "P2-2: reuse_existing must preserve valid exit and adopt unset exit with history");
    require(!sess.undo().empty() &&
                dst_map->getHouse(1)->entry_position == Position(10, 10, 7) &&
                !dst_map->getHouse(2)->entry_position.isPositive(),
            "P2-2: Undo of 0-tile house-exit update must restore previous unset exit");
  }

  // Waypoint overwrite_existing == false preserves existing target waypoint;
  // newly inserted house with all tiles OOB is pruned cleanly.
  {
    auto dst_owned = makeTfsMap(64, 64);
    auto *dst_map = dst_owned.get();
    dst_map->addWaypoint("Temple", Position{10, 10, 7});

    auto src = makeTfsMap(256, 256);
    src->addWaypoint("Temple", Position{25, 25, 7});
    src->addWaypoint("FreshWP", Position{30, 30, 7});
    auto oob_house = std::make_unique<House>(7);
    oob_house->name = "OobHouse";
    src->addHouse(std::move(oob_house));
    Tile *oob_tile = putGround(*src, cd, {200, 200, 7}, 100);
    oob_tile->setHouseId(7);
    src->addHouseTile(7, {200, 200, 7});
    putGround(*src, cd, {15, 15, 7}, 100);

    AppLogic::EditorSession sess(std::make_unique<MapInstance>(std::move(dst_owned)), 35);
    MapMergeService::MergeOptions opts;
    opts.overwrite_existing = false;
    opts.expand_to_fit = false;
    const auto res = merger.merge(sess, *src, opts, &sess.getHistoryManager());
    require(res.success && res.waypoints_merged == 1 && res.houses_merged == 0 &&
                dst_map->getHouse(7) == nullptr &&
                dst_map->getWaypointByName("Temple")->position == Position(10, 10, 7) &&
                dst_map->getWaypointByName("FreshWP")->position == Position(30, 30, 7),
            "Non-overwrite merge must preserve existing waypoint and prune empty OOB houses");
  }

  std::cout << "[PASS] P1-6/P1-7 SmartMerge, P1-8 OOB teleports, P2-1 spawns, P2-2 exit/waypoint/empty-house rules\n";
}

void testDeferredCatalogCommitCancelBudgetAndDialogReset() {
  TestHarness::ScopedTempDir tmp("tme_import_p1_2_p1_3");
  const auto codecs = IO::ZoneCodecRegistry::createDefault();

  auto makeSourceWithLocalCreature = [&](const fs::path &dir, const std::string &stem,
                                         const std::string &local_name,
                                         const std::string &missing_name,
                                         const Position &tile_pos,
                                         int extra_tiles = 0) {
    fs::create_directories(dir);
    ClientDataService build_cd;
    initCatalog(build_cd, ItemDataSource::OTB);
    auto src = makeTfsMap(256, 256);
    putGround(*src, build_cd, tile_pos, 100);
    for (int i = 1; i <= extra_tiles; ++i) {
      putGround(*src, build_cd, {tile_pos.x + i, tile_pos.y, tile_pos.z}, 100);
    }
    src->setSpawnFile(stem + "-spawn.xml");
    const fs::path otbm = dir / (stem + ".otbm");
    require(IO::OtbmWriter::write(otbm, *src, OtbmVersion::V3,
                                  &build_cd.getItemDefinitionStore()).success,
            "Failed writing test source OTBM");
    writeTextFile(
        dir / (stem + "-spawn.xml"),
        "<spawns>\n"
        "  <spawn centerx=\"" + std::to_string(tile_pos.x) +
            "\" centery=\"" + std::to_string(tile_pos.y) +
            "\" centerz=\"" + std::to_string(tile_pos.z) + "\" radius=\"2\">\n"
        "    <monster name=\"" + missing_name + "\" x=\"0\" y=\"0\" z=\"" +
            std::to_string(tile_pos.z) + "\" spawntime=\"60\"/>\n"
        + (extra_tiles >= 1
               ? ("    <monster name=\"" + local_name + "\" x=\"1\" y=\"0\" z=\"" +
                  std::to_string(tile_pos.z) + "\" spawntime=\"60\"/>\n")
               : std::string{})
        + "  </spawn>\n"
        "</spawns>\n");
    writeTextFile(
        dir / "creatures.xml",
        "<creatures><monsters><monster name=\"" + local_name +
            "\" looktype=\"131\"/></monsters></creatures>\n");
    return otbm;
  };

  // P1-2a: SpawnImportBehavior::DontImport skips catalog commit completely
  {
    const fs::path otbm = makeSourceWithLocalCreature(
        tmp.path / "dont_import", "src", "DontImportLocal", "DontImportMissing",
        {10, 10, 7});
    ClientDataService cd;
    initCatalog(cd, ItemDataSource::OTB);
    AppLogic::MapTabManager tabs;
    tabs.openMap(makeTfsMap(64, 64), tmp.path / "target_dont.otbm");
    Services::UserFeedback::FeedbackService feedback;
    Presentation::ImportMapController ctrl;
    AppLogic::OperationCoordinator op_coord;

    UI::ImportMapDialog::ImportOptions opts;
    opts.source_path = otbm;
    opts.spawn_mode = SpawnImportBehavior::DontImport;
    ctrl.startImport({.tab_manager = &tabs,
                      .client_data = &cd,
                      .zone_codecs = &codecs,
                      .feedback = &feedback,
                      .operation_runner = &op_coord},
                     opts);
    drainCoordinator(op_coord);
    require(tabs.getActiveSession()->getMap()->getTile({10, 10, 7}) != nullptr &&
                cd.getCreatureType("DontImportLocal", false) == nullptr &&
                cd.getCreatureType("DontImportMissing", false) == nullptr,
            "P1-2: SpawnImportBehavior::DontImport must not mutate ClientDataService");
  }

  // P1-2b: All-OOB skip does not write backup snapshot or mutate catalog
  {
    const fs::path oob_dir = tmp.path / "oob_noop";
    const fs::path otbm = makeSourceWithLocalCreature(
        oob_dir, "oob", "OobLocal", "OobMissing", {200, 200, 7});
    ClientDataService cd;
    initCatalog(cd, ItemDataSource::OTB);
    AppLogic::MapTabManager tabs;
    tabs.openMap(makeTfsMap(64, 64), oob_dir / "target_oob.otbm");
    Services::UserFeedback::FeedbackService feedback;
    Presentation::ImportMapController ctrl;
    AppLogic::OperationCoordinator op_coord;

    UI::ImportMapDialog::ImportOptions opts;
    opts.source_path = otbm;
    opts.create_backup_snapshot = true;
    ctrl.startImport({.tab_manager = &tabs,
                      .client_data = &cd,
                      .zone_codecs = &codecs,
                      .feedback = &feedback,
                      .operation_runner = &op_coord,
                      .backup_fallback_dir = oob_dir},
                     opts);
    drainCoordinator(op_coord);
    require(feedback.frontModal() != nullptr &&
                feedback.frontModal()->title == "Imported Tiles Out of Bounds",
            "Expected OOB prompt");
    feedback.resolveFrontChoice(1u); // Skip Out-of-Bounds
    drainCoordinator(op_coord);

    bool wrote_snap = false;
    for (const auto &e : fs::directory_iterator(oob_dir)) {
      if (Utils::fromUtf8Path(e.path().filename()).find("_import_map_") !=
          std::string::npos) {
        wrote_snap = true;
      }
    }
    require(!wrote_snap && cd.getCreatureType("OobLocal", false) == nullptr &&
                cd.getCreatureType("OobMissing", false) == nullptr,
            "P1-2: All-OOB skip must skip backup snapshot and catalog commit");
  }

  // P1-2c: Real mid-merge cancel after partial chunk mutation rolls back map & leaves ClientDataService untouched
  {
    const fs::path cancel_dir = tmp.path / "cancel_merge";
    fs::create_directories(cancel_dir);
    ClientDataService build_cd;
    initCatalog(build_cd, ItemDataSource::OTB);
    auto src_cancel = makeTfsMap(256, 256);
    putGround(*src_cancel, build_cd, {10, 10, 7}, 100);
    putGround(*src_cancel, build_cd, {200, 200, 7}, 100);
    src_cancel->setSpawnFile("cancel-spawn.xml");
    const fs::path otbm = cancel_dir / "cancel.otbm";
    require(IO::OtbmWriter::write(otbm, *src_cancel, OtbmVersion::V3,
                                  &build_cd.getItemDefinitionStore()).success,
            "Failed writing multi-chunk cancel source OTBM");
    writeTextFile(
        cancel_dir / "cancel-spawn.xml",
        "<spawns>\n"
        "  <spawn centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"2\">\n"
        "    <monster name=\"CancelLocal\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>\n"
        "  </spawn>\n"
        "  <spawn centerx=\"200\" centery=\"200\" centerz=\"7\" radius=\"2\">\n"
        "    <monster name=\"CancelMissing\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>\n"
        "  </spawn>\n"
        "</spawns>\n");
    writeTextFile(
        cancel_dir / "creatures.xml",
        "<creatures><monsters><monster name=\"CancelLocal\" looktype=\"131\"/></monsters></creatures>\n");

    ClientDataService cd;
    initCatalog(cd, ItemDataSource::OTB);
    AppLogic::MapTabManager tabs;
    tabs.openMap(makeTfsMap(64, 64), cancel_dir / "target_cancel.otbm");
    Services::UserFeedback::FeedbackService feedback;
    Presentation::ImportMapController ctrl;
    AppLogic::OperationCoordinator op_coord;

    UI::ImportMapDialog::ImportOptions opts;
    opts.source_path = otbm;
    ctrl.startImport({.tab_manager = &tabs,
                      .client_data = &cd,
                      .zone_codecs = &codecs,
                      .feedback = &feedback,
                      .operation_runner = &op_coord},
                     opts);
    drainCoordinator(op_coord);
    require(feedback.frontModal() != nullptr &&
                feedback.frontModal()->title == "Imported Tiles Out of Bounds",
            "Expected OOB prompt before merge");
    feedback.resolveFrontChoice(0u); // Starts Track B MapMergeTask (begin() expands target to 201x201)
    auto *dst_map = tabs.getActiveSession()->getMap();
    require(op_coord.isRunning() && dst_map->getWidth() == 201u &&
                dst_map->getHeight() == 201u,
            "MapMergeTask must be running with target expanded to 201x201 before cancel");
    op_coord.requestCancel();
    drainCoordinator(op_coord);

    require(dst_map->getWidth() == 64u && dst_map->getHeight() == 64u &&
                dst_map->getTile({10, 10, 7}) == nullptr &&
                dst_map->getTile({200, 200, 7}) == nullptr &&
                cd.getCreatureType("CancelLocal", false) == nullptr &&
                cd.getCreatureType("CancelMissing", false) == nullptr,
            "P1-2: Controller mid-merge cancel must roll back map AND leave ClientDataService untouched");

    // Deterministic zero-budget mid-merge cancel: step chunk 0, verify partial mutation, cancel -> full rollback!
    const auto loaded_src = MapOtbmLoadService::load(OtbmMapLoadRequest{
        .path = otbm, .client_data = &cd, .zone_codecs = &codecs,
        .scan_map_local_creatures = true});
    require(loaded_src.success && loaded_src.map != nullptr, "Reloading multi-chunk cancel source failed");
    auto res_cancel = std::make_shared<MapMergeService::MergeResult>();
    MapMergeService::MergeOptions zopts;
    zopts.expand_to_fit = true;
    auto *sess = tabs.getActiveSession();
    auto task = MapMergeService::createMergeTask({
        .target = sess,
        .source = std::shared_ptr<const ChunkedMap>(loaded_src.map.get(), [](const ChunkedMap *) {}),
        .options = zopts,
        .history = &sess->getHistoryManager(),
        .item_store = &cd.getItemDefinitionStore(),
        .result = res_cancel,
    });
    require(op_coord.startTimeSlicedTask({
                .task = std::move(task),
                .frame_budget = std::chrono::microseconds{0},
            }),
            "Zero-budget mid-merge cancel task failed to start");
    op_coord.tick(); // Processes exactly chunk 0
    require(op_coord.isRunning() && dst_map->getWidth() == 201u &&
                dst_map->getTileCount() == 1u,
            "Zero-budget tick 1 must merge exactly 1 of 2 chunks before cancel");
    op_coord.requestCancel();
    drainCoordinator(op_coord);
    require(dst_map->getWidth() == 64u && dst_map->getHeight() == 64u &&
                dst_map->getTileCount() == 0u && !sess->canUndo() &&
                cd.getCreatureType("CancelLocal", false) == nullptr &&
                cd.getCreatureType("CancelMissing", false) == nullptr,
            "P1-2: Zero-budget mid-merge cancel after chunk 0 mutation must roll back 100%");
  }

  // P1-3: Over undo-budget prompt ([Backup & Import] / [Import Without Undo] / [Cancel])
  {
    const fs::path bud_dir = tmp.path / "over_budget";
    const fs::path otbm = makeSourceWithLocalCreature(
        bud_dir, "big", "BudgetLocal", "BudgetMissing", {10, 10, 7}, 4); // 5 tiles
    ClientDataService cd;
    initCatalog(cd, ItemDataSource::OTB);
    AppLogic::MapTabManager tabs;
    auto dst = makeTfsMap(64, 64);
    tabs.openMap(std::move(dst), bud_dir / "target_budget.otbm");
    auto *sess = tabs.getActiveSession();
    // Seed an existing undo entry so we can verify Cancel keeps it and Confirm clears it
    sess->getHistoryManager().beginOperation("Seed", ActionType::Draw);
    sess->getHistoryManager().recordTileBefore({1, 1, 7}, nullptr);
    putGround(*sess->getMap(), cd, {1, 1, 7}, 100);
    sess->getHistoryManager().endOperation(sess->getMap());
    require(sess->canUndo(), "Precondition: undo history must be non-empty");

    Services::UserFeedback::FeedbackService feedback;
    Presentation::ImportMapController ctrl;
    AppLogic::OperationCoordinator op_coord;
    UI::ImportMapDialog::ImportOptions opts;
    opts.source_path = otbm;

    // 1. Choose Cancel -> preserves undo history and leaves target untouched
    ctrl.startImport({.tab_manager = &tabs,
                      .client_data = &cd,
                      .zone_codecs = &codecs,
                      .feedback = &feedback,
                      .operation_runner = &op_coord,
                      .backup_fallback_dir = bud_dir,
                      .max_undo_tiles = 2u},
                     opts);
    drainCoordinator(op_coord);
    const auto bud_modal = feedback.frontModal();
    require(bud_modal != nullptr &&
                bud_modal->kind == Services::UserFeedback::ModalKind::Choice &&
                bud_modal->title == "Import Exceeds Undo Budget" &&
                bud_modal->options.size() == 3u &&
                bud_modal->options[0].label == "Backup & Import" &&
                bud_modal->options[1].label == "Import Without Undo" &&
                bud_modal->options[2].label == "Cancel",
            "P1-3: Over-budget import must show Pattern A [Backup & Import] [Import Without Undo] [Cancel]");
    feedback.resolveFrontChoice(2u); // Cancel
    require(sess->canUndo() && sess->getMap()->getTile({10, 10, 7}) == nullptr,
            "P1-3: Cancelling over-budget prompt must preserve undo history & map");

    // 2. Choose [Backup & Import] -> writes async backup snapshot, merges, clears undo, commits catalog
    ctrl.startImport({.tab_manager = &tabs,
                      .client_data = &cd,
                      .zone_codecs = &codecs,
                      .feedback = &feedback,
                      .operation_runner = &op_coord,
                      .backup_fallback_dir = bud_dir,
                      .max_undo_tiles = 2u},
                     opts);
    drainCoordinator(op_coord);
    feedback.resolveFrontChoice(0u); // Backup & Import
    require(op_coord.isRunning(), "P1-3/P1-4: Backup & Import must run async backup");
    drainCoordinator(op_coord);

    bool wrote_snap = false;
    for (const auto &e : fs::directory_iterator(bud_dir)) {
      if (Utils::fromUtf8Path(e.path().filename()).find("_import_map_") !=
          std::string::npos) {
        wrote_snap = true;
      }
    }
    require(wrote_snap && !sess->canUndo() &&
                sess->getMap()->getTile({10, 10, 7}) != nullptr &&
                cd.getCreatureType("BudgetLocal", false) != nullptr &&
                cd.getCreatureType("BudgetMissing", false) != nullptr,
            "P1-3/P1-2: Backup & Import must create snapshot, merge, clear undo, and commit catalog post-merge");
  }

  // P2-4: MapMergeTask::cancel() on over-budget merge clears stale undo history
  {
    ClientDataService cd;
    initCatalog(cd, ItemDataSource::OTB);
    auto dst_owned = makeTfsMap(128, 128);
    auto *dst_map = dst_owned.get();
    AppLogic::EditorSession sess(std::make_unique<MapInstance>(std::move(dst_owned)), 40);
    sess.getHistoryManager().beginOperation("Prior", ActionType::Draw);
    sess.getHistoryManager().recordTileBefore({1, 1, 7}, nullptr);
    putGround(*dst_map, cd, {1, 1, 7}, 100);
    sess.getHistoryManager().endOperation(dst_map);
    require(sess.canUndo(), "Precondition: history must be non-empty");

    auto src = std::make_shared<ChunkedMap>();
    src->createNew(128, 128, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
    // Spread across 2 chunks so 1 zero-budget step merges 1 chunk and leaves Running
    putGround(*src, cd, {10, 10, 7}, 100);
    putGround(*src, cd, {11, 10, 7}, 100);
    putGround(*src, cd, {50, 50, 7}, 100);

    auto res = std::make_shared<MapMergeService::MergeResult>();
    MapMergeService::MergeOptions opts;
    opts.max_undo_tiles = 1u;
    auto task = MapMergeService::createMergeTask({
        .target = &sess,
        .source = src,
        .options = opts,
        .history = &sess.getHistoryManager(),
        .result = res,
    });
    Core::UserFeedback::AtomicProgressChannel reporter("Test", false, true);
    require(task->begin(reporter), "Over-budget task begin failed");
    const auto st = task->step(Core::Jobs::ITimeSlicedTask::Duration::zero(), reporter);
    require(st == Core::Jobs::TaskStepStatus::Running,
            "Zero-budget step over 2 chunks must return Running after first chunk");
    task->cancel();
    require(!sess.canUndo() && res->history_cleared,
            "P2-4: MapMergeTask::cancel() on mutated over-budget merge must clear stale undo history");
  }

  // P2-7: ImportMapDialog::setOptions clears stale path when given empty source_path
  {
    const fs::path dummy = tmp.path / "reset_test.otbm";
    writeTextFile(dummy, "OTBM");
    UI::ImportMapDialog dlg;
    dlg.show();
    dlg.setSourcePath(dummy);
    require(dlg.getOptions().source_path == dummy, "setSourcePath precondition failed");
    UI::ImportMapDialog::ImportOptions empty_opts;
    dlg.setOptions(empty_opts);
    require(dlg.getOptions().source_path.empty(),
            "P2-7: ImportMapDialog::setOptions with empty source_path must clear prior path");
  }

  std::cout << "[PASS] P1-2 deferred catalog, P1-3 undo budget modal, P2-4 over-budget cancel, P2-7 dialog reset\n";
}

void testScopedCatalogCommitBackupCancelSplitAliasAndImportMonsters() {
  TestHarness::ScopedTempDir tmp("tme_import_wave5_p0_7_8_9");
  const auto codecs = IO::ZoneCodecRegistry::createDefault();

  // 1. [P0-7] applyImportedCreatureCommit: never overwrite existing catalog
  //    entries, never import OOB/unmerged creatures, never touch unrelated tiles.
  {
    ClientDataService cd;
    initCatalog(cd, ItemDataSource::OTB);
    CreatureType existing_demon;
    existing_demon.name = "Demon";
    existing_demon.is_npc = false;
    existing_demon.outfit.lookType = 35u;
    require(cd.upsertCreatureType(existing_demon, true) != nullptr,
            "Failed seeding existing Demon in ClientDataService");

    auto dst = makeTfsMap(64, 64);
    Tile *untouched = putGround(*dst, cd, {2, 2, 7}, 100);
    auto untouched_cr = std::make_unique<Creature>("Demon", 60, 0, false);
    untouched_cr->outfit.lookType = 77u; // Distinct pre-existing outfit on untouched tile
    untouched->setMonster(std::move(untouched_cr));

    Tile *merged_existing = putGround(*dst, cd, {10, 10, 7}, 100);
    merged_existing->setMonster(std::make_unique<Creature>("Demon", 60, 0, false));
    Tile *merged_new = putGround(*dst, cd, {11, 10, 7}, 100);
    merged_new->setMonster(std::make_unique<Creature>("BossCustom", 60, 0, false));

    SidecarLoadSummary summary;
    summary.loaded_creatures = 3;
    CreatureType override_demon;
    override_demon.name = "Demon";
    override_demon.is_npc = false;
    override_demon.outfit.lookType = 999u; // Must NOT overwrite lookType=35!
    CreatureType new_boss;
    new_boss.name = "BossCustom";
    new_boss.is_npc = false;
    new_boss.outfit.lookType = 144u;
    CreatureType oob_local;
    oob_local.name = "OobUnused";
    oob_local.is_npc = false;
    oob_local.outfit.lookType = 200u;
    summary.map_local_creatures = {override_demon, new_boss, oob_local};
    summary.missing_creatures = {PendingMissingCreature{"OobMissing", false}};

    const std::vector<Position> merged_pos{{10, 10, 7}, {11, 10, 7}};
    const auto commit = MapSidecarLoader::applyImportedCreatureCommit(
        *dst, cd, summary, merged_pos);
    require(commit.catalog_mutated && commit.map_local_upserted == 1u &&
                commit.missing_synthesized == 0u,
            "P0-7: Only newly merged map-local creature should be upserted");
    require(cd.getCreatureType("Demon", false)->outfit.lookType == 35u,
            "P0-7: Existing catalog creature definition must NOT be overwritten");
    require(cd.getCreatureType("BossCustom", false) != nullptr &&
                cd.getCreatureType("BossCustom", false)->outfit.lookType == 144u,
            "P0-7: Merged new local creature must be registered");
    require(cd.getCreatureType("OobUnused", false) == nullptr &&
                cd.getCreatureType("OobMissing", false) == nullptr,
            "P0-7: Unmerged/OOB local & missing creatures must NOT pollute catalog");
    require(untouched->getMonster()->outfit.lookType == 77u &&
                merged_existing->getMonster()->outfit.lookType == 35u &&
                merged_new->getMonster()->outfit.lookType == 144u,
            "P0-7: Untouched target tiles must NOT be restamped; merged tiles must use safe outfits");
  }

  // 2. [P0-8] Cancellable MapBackupService::createSnapshot leaves no partial file
  {
    const fs::path snap_dir = tmp.path / "snap_cancel";
    fs::create_directories(snap_dir);
    ClientDataService cd;
    initCatalog(cd, ItemDataSource::OTB);
    auto map = makeTfsMap(64, 64);
    putGround(*map, cd, {10, 10, 7}, 100);
    map->setFilename(Utils::fromUtf8Path(snap_dir / "source.otbm"));

    const auto snap = MapBackupService::createSnapshot(
        *map, MapBackupSnapshotOptions{
                  .tag = "import_map",
                  .fallback_dir = snap_dir,
                  .client_data = &cd,
                  .zone_codecs = &codecs,
                  .is_cancelled = []() { return true; },
              });
    require(!snap.success && snap.cancelled,
            "P0-8: Cancelled snapshot must report cancelled=true and success=false");
    bool any_snap_file = false;
    for (const auto &e : fs::directory_iterator(snap_dir)) {
      if (Utils::fromUtf8Path(e.path().filename()).find("_import_map_") !=
          std::string::npos) {
        any_snap_file = true;
      }
    }
    require(!any_snap_file, "P0-8: Cancelled snapshot must leave zero snapshot files");
  }

  // 3. [P0-9] Canary split-spawn load falling back to unified -spawn.xml must NOT alias monster_file
  {
    const fs::path alias_dir = tmp.path / "split_alias";
    fs::create_directories(alias_dir);
    ClientDataService cd;
    initCatalog(cd, ItemDataSource::Protobuf);
    auto map = makeCanaryMap(64, 64);
    putGround(*map, cd, {10, 10, 7}, 100);
    map->setSpawnFile("world-spawn.xml");
    map->setMonsterFile("");
    const fs::path otbm = alias_dir / "world.otbm";
    writeTextFile(
        alias_dir / "world-spawn.xml",
        "<spawns>\n"
        "  <spawn centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"2\">\n"
        "    <monster name=\"Dragon\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>\n"
        "  </spawn>\n"
        "</spawns>\n");

    std::vector<std::string> warnings;
    const auto sum = MapSidecarLoader::loadAll(
        otbm, *map,
        SidecarLoadOptions{.zone_codecs = &codecs, .client_data = &cd},
        warnings);
    require(!sum.cancelled && sum.loaded_creatures == 1 &&
                map->getMonsterFile().empty() &&
                map->getSpawnFile() == "world-spawn.xml",
            "P0-9: Canary split load reading legacy -spawn.xml must NOT alias monster_file to world-spawn.xml");
  }

  // 4. ImportMonstersController: MIN_SPAWN_TIME=10 clamping + split-file ReplaceAll scoping
  {
    const fs::path im_dir = tmp.path / "import_monsters";
    fs::create_directories(im_dir);
    ClientDataService cd;
    initCatalog(cd, ItemDataSource::Protobuf);
    auto map = makeCanaryMap(64, 64);
    Tile *t_mon = putGround(*map, cd, {10, 10, 7}, 100);
    Tile *t_npc = putGround(*map, cd, {20, 20, 7}, 100);
    t_mon->setSpawn(std::make_unique<Spawn>(Position{10, 10, 7}, 2, SpawnKind::Monster, 0));
    t_mon->setMonster(std::make_unique<Creature>("OldOrc", 60, 0, false));
    t_npc->setSpawn(std::make_unique<Spawn>(Position{20, 20, 7}, 0, SpawnKind::Npc, 2));
    t_npc->setNpc(std::make_unique<Creature>("ExistingSam", 60, 2, true));

    const fs::path mon_xml = im_dir / "new-monster.xml";
    writeTextFile(
        mon_xml,
        "<monsters>\n"
        "  <monster centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"2\">\n"
        "    <monster name=\"Dragon\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"3\"/>\n"
        "    <monster name=\"Dragon Lord\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"2\"/>\n"
        "  </monster>\n"
        "</monsters>\n");

    HistoryManager history;
    UI::ImportMonstersDialog::ImportOptions opts;
    opts.source_path = mon_xml;
    opts.import_mode = UI::ImportMonstersDialog::ImportMode::Spawns;
    opts.merge_mode = UI::ImportMonstersDialog::MergeMode::ReplaceAll;
    const auto res = Presentation::ImportMonstersController::importSpawns(
        *map, history, opts, &cd);
    require(res.success && t_mon->hasMonster() &&
                t_mon->getMonster()->name == "Dragon" &&
                t_mon->getMonster()->spawn_time == Config::Spawn::MIN_SPAWN_TIME &&
                t_mon->getMonster()->alternatives.size() == 1u &&
                t_mon->getMonster()->alternatives[0].spawn_time ==
                    Config::Spawn::MIN_SPAWN_TIME,
            "ImportMonstersController must clamp spawn_time >= MIN_SPAWN_TIME (10s) on primary and alternatives");
    require(t_npc->hasSpawn() && t_npc->getSpawn()->isNpcOnly() &&
                t_npc->hasNpc() && t_npc->getNpc()->name == "ExistingSam",
            "ReplaceAll with <monsters> split XML must preserve existing NPCs and NPC spawns");
  }

  std::cout << "[PASS] P0-7 scoped catalog commit, P0-8 backup cancel, P0-9 split alias, ImportMonsters rules\n";
}

} // namespace

int main() {
  try {
    testDefaultOffsetAndNegativeZClamping();
    testWorkerConstClientDataSafety();
    testOobExpansionSkipAndRollback();
    testFullFileAndFiveSidecarsRoundTrip();
    testMergeGroundSafetyZonesFluidsAndBudget();
    testControllerGuardsBackupAndSync();
    testZonelessTargetZoneAdoption();
    testSidecarSpawnWarningsAndCrossFamilyFluidDetection();
    testSmartMergeCollisionsTownPreservationTeleportsAndSpawnRules();
    testDeferredCatalogCommitCancelBudgetAndDialogReset();
    testScopedCatalogCommitBackupCancelSplitAliasAndImportMonsters();
    std::cout << "ALL ImportMapTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "ImportMapTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
