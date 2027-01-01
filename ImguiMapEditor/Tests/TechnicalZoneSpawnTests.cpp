#include "Application/ClientVersionManager.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/EditorSession.h"
#include "Application/MapOperationHandler.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/CopyBuffer.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/MapInstance.h"
#include "Domain/Spawn.h"
#include "Domain/SpawnQueries.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/HotkeyTomlReader.h"
#include "IO/MapFormatDetector.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Presentation/Overlays/ZoneOverlay.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ClipboardService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Map/MapCleanupService.h"
#include "Services/Map/MapEditingService.h"
#include "Services/Map/SpawnValidatorService.h"
#include "Services/MapMergeService.h"
#include "Tests/FeedbackTestSupport.h"
#include "Services/Preview/SpawnPreviewProvider.h"
#include "UI/Helpers/BuiltinToolDescriptors.h"
#include "Services/Preview/ZoneBrushPreviewProvider.h"
#include "Services/Selection/SelectionService.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Domain/Zones/ZoneToolRegistry.h"
#include "Tests/TestEntry.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace fs = std::filesystem;

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Preview;
using namespace MapEditor::Services::Selection;
using namespace MapEditor::AppLogic;
using namespace MapEditor::Brushes;
using namespace MapEditor::IO;

void require(bool cond, const std::string &msg) {
  if (!cond) throw std::runtime_error(msg);
}

struct TempDirGuard {
  fs::path dir;
  TempDirGuard() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    dir = fs::temp_directory_path() / ("tme_tech_zone_spawn_" + std::to_string(stamp));
    fs::create_directories(dir);
  }
  ~TempDirGuard() { std::error_code ec; fs::remove_all(dir, ec); }
};

ItemType makeGroundType() {
  ItemType t;
  t.server_id = 100; t.client_id = 100; t.group = ItemGroup::Ground; t.name = "grass";
  return t;
}

Tile *addGrass(ChunkedMap &map, const Position &pos, const ItemType &ground) {
  Tile *tile = map.getOrCreateTile(pos);
  auto item = std::make_unique<Item>(ground.server_id);
  item->setType(&ground);
  tile->setGround(std::move(item));
  return tile;
}

std::unique_ptr<ChunkedMap> makeZonedMap(uint16_t w, uint16_t h, OtbmVersion v,
                                         SpawnStorageMode sm, std::string_view zoneSys) {
  auto m = std::make_unique<ChunkedMap>();
  const bool v5 = (v == OtbmVersion::V5);
  m->createNew(w, h, v5 ? 1525 : 1098, static_cast<uint32_t>(v), v5 ? 0 : 3, v5 ? 0 : 57);
  m->setFormatProfile(MapFormatProfile{
      .otbm_version = v,
      .spawn_mode = sm,
      .zone_system_id = std::string(zoneSys)});
  if (zoneSys == ZoneSystems::kCanary) m->setZoneStore(std::make_unique<CanaryZoneStore>());
  else if (zoneSys == ZoneSystems::kTfs) m->setZoneStore(std::make_unique<TfsZoneStore>());
  return m;
}

void runStroke(BrushController &bc, uint32_t mods, bool erase,
               const Position &a, const Position &b) {
  bc.beginStroke(mods, erase);
  bc.continueStroke(a);
  if (b != a) bc.continueStroke(b);
  bc.endStroke(erase);
}

void testCanaryStoreToolBrushAndPreview(const ItemType &ground) {
  auto map = makeZonedMap(32, 32, OtbmVersion::V5, SpawnStorageMode::SplitMonsterNpc,
                          ZoneSystems::kCanary);
  auto *store = map->getCanaryZoneStore();
  HistoryManager hist;
  const Position p1{5, 5, 7}, p2{6, 5, 7}, voidPos{9, 9, 7};
  addGrass(*map, p1, ground);
  addGrass(*map, p2, ground);
  store->addZoneId(p1, 1);

  const uint16_t bossId = store->createZone("Boss");
  require(bossId == 2, "createZone must skip orphan tile ID 1");
  require(store->createZone("Boss") == 0, "createZone must reject exact-case duplicate");
  require(store->createZone("default") == 0 && store->createZone("Default") == 0,
          "createZone must reject reserved 'default' zone name (P1-12)");
  const uint16_t arenaId = store->createZone("Arena");
  require(arenaId == 3 && !store->renameZone(arenaId, "Boss") &&
              !store->renameZone(arenaId, "default"),
          "Case-sensitive rename collision or reserved 'default' rejection failed");

  hist.beginOperation("Rename zone", ActionType::Properties);
  hist.recordZoneMetadataBefore(map.get());
  require(store->renameZone(arenaId, "Colosseum"), "renameZone failed");
  hist.endOperation(map.get());
  require(store->getZoneName(arenaId) == "Colosseum", "Renamed mismatch");
  require(!hist.undo(map.get()).empty() && store->getZoneName(arenaId) == "Arena", "Undo rename failed");
  require(!hist.redo(map.get()).empty() && store->getZoneName(arenaId) == "Colosseum", "Redo rename failed");

  store->addZoneId(p2, bossId);
  hist.beginOperation("Remove zone", ActionType::Delete);
  hist.recordZoneMetadataBefore(map.get());
  hist.recordZonePositionBefore(map.get(), p2);
  require(store->removeZone(bossId), "removeZone failed");
  hist.endOperation(map.get());
  require(!store->getZones().contains(bossId) && !store->hasZoneId(p2, bossId), "removeZone strip failed");
  require(!hist.undo(map.get()).empty() && store->getZones().contains(bossId) &&
              store->hasZoneId(p2, bossId), "Undo removeZone failed");
  require(!hist.redo(map.get()).empty() && !store->getZones().contains(bossId), "Redo removeZone failed");

  auto tools = ZoneToolRegistry::createDefault();
  auto *canaryTool = tools.find(ZoneSystems::kCanary);
  require(canaryTool != nullptr, "Missing Canary tool");
  canaryTool->setActiveZoneId(bossId);
  require(!canaryTool->canDraw(*map, p2) && !canaryTool->draw(*map, p2, &hist),
          "CanaryZoneToolBehavior must reject deleted zone ID");

  BrushController bc;
  BrushSettingsService settings;
  bc.setBrushSettingsService(&settings);
  bc.setZoneToolRegistry(&tools);
  bc.initialize(map.get(), &hist, nullptr);
  bc.getZoneBrush()->setZoneId(arenaId, "Colosseum");
  ::TestHarness::setTestBrush(bc, bc.getZoneBrush());

  const uint32_t revBefore = map->getRevision();
  runStroke(bc, 0, false, voidPos, voidPos);
  require(map->getRevision() == revBefore && map->getTile(voidPos) == nullptr,
          "ZoneBrush draw on void must be a no-op");

  store->addZoneId(voidPos, arenaId);
  runStroke(bc, 0, true, voidPos, voidPos);
  require(!store->hasDataAt(voidPos) && map->getTile(voidPos) == nullptr,
          "ZoneBrush undraw on void must clear orphan without ghost tile");

  ZoneBrushPreviewProvider preview(0x80FFFFFFu, &settings, false,
                                   Core::TileIndicatorType::None, bc.getZoneBrush(), map.get());
  preview.updateCursorPosition(p2);
  preview.prepare();
  require(!preview.getTiles().empty() && !preview.getTiles().front().is_invalid, "Grounded tile invalid");
  const uint32_t colArena = preview.getTiles().front().zone_color;

  bc.getZoneBrush()->setZoneId(bossId, "Deleted");
  preview.updateCursorPosition(p2);
  preview.prepare();
  require(!preview.getTiles().empty() && preview.getTiles().front().is_invalid &&
              preview.getTiles().front().zone_color != colArena,
          "Deleted Canary zone must update preview color dynamically and mark invalid");

  bc.getZoneBrush()->setZoneId(arenaId, "Colosseum");
  preview.updateCursorPosition(voidPos);
  preview.prepare();
  require(!preview.getTiles().empty() && preview.getTiles().front().is_invalid, "Void tile must be invalid");
}

void testTfsOverlayDedupAndCleanup(const ItemType &ground) {
  auto tfsMap = makeZonedMap(32, 32, OtbmVersion::V2, SpawnStorageMode::Unified, ZoneSystems::kTfs);
  auto *tfs = tfsMap->getTfsZoneStore();
  const Position p1{10, 10, 7}, p2{11, 10, 7}, groundless{12, 10, 7};
  addGrass(*tfsMap, p1, ground);
  addGrass(*tfsMap, p2, ground);
  tfsMap->getOrCreateTile(groundless);
  tfs->addZoneId(p1, 1); tfs->addZoneId(p1, 2);
  tfs->addZoneId(p2, 1); tfs->addZoneId(p2, 2);
  tfs->addZoneId(groundless, 7);

  std::vector<ZoneOverlayPrimitive> prims;
  tfs->collectOverlayPrimitivesForActiveZone(0, 0, 20, 20, 7, 2, prims);
  int combinedLabels = 0;
  bool foundSplit = false;
  const ZoneColor c2 = TileZoneStoreBase::colorForId(2), c1 = TileZoneStoreBase::colorForId(1);
  for (const auto &pr : prims) {
    if (const auto *lbl = std::get_if<ZoneClusterLabelPrimitive>(&pr)) {
      if (lbl->text == "zone id: 1/2") { ++combinedLabels; require(lbl->a == 255, "Active label alpha"); }
    } else if (const auto *cell = std::get_if<TileCellOverlayPrimitive>(&pr); cell && cell->pos == p1) {
      foundSplit = true;
      require(cell->has_secondary && cell->r == c2.r && cell->g == c2.g && cell->b == c2.b &&
                  cell->r2 == c1.r && cell->g2 == c1.g && cell->b2 == c1.b, "Golden-ratio split mismatch");
    }
  }
  require(combinedLabels == 1 && foundSplit, "TFS overlay must emit 1 deduped label + split cell");

  const auto tfsClean = MapCleanupService::cleanInvalidZones(*tfsMap);
  require(tfsClean.items_removed == 1 && !tfs->hasDataAt(groundless) && tfs->hasZoneId(p1, 1),
          "cleanInvalidZones must strip groundless TFS zone only");

  auto canMap = makeZonedMap(32, 32, OtbmVersion::V5, SpawnStorageMode::SplitMonsterNpc, ZoneSystems::kCanary);
  auto *cz = canMap->getCanaryZoneStore();
  cz->addZone(4, "ValidZone");
  addGrass(*canMap, p1, ground);
  canMap->getOrCreateTile(groundless);
  cz->addZoneId(p1, 4); cz->addZoneId(p1, 99); cz->addZoneId(groundless, 4);
  const auto canClean = MapCleanupService::cleanInvalidZones(*canMap);
  require(canClean.items_removed == 2 && cz->hasZoneId(p1, 4) &&
              !cz->hasZoneId(p1, 99) && !cz->hasDataAt(groundless),
          "cleanInvalidZones must strip orphan and groundless Canary refs");
}

void testZoneClipboardMoveMergeAndStartupProfile(const fs::path &root, const ItemType &ground) {
  auto srcMap = makeZonedMap(32, 32, OtbmVersion::V5, SpawnStorageMode::SplitMonsterNpc, ZoneSystems::kCanary);
  auto *srcCz = srcMap->getCanaryZoneStore();
  srcCz->addZone(5, "Boss"); srcCz->addZone(9, "Arena");
  addGrass(*srcMap, {10, 10, 7}, ground); addGrass(*srcMap, {11, 10, 7}, ground);
  srcCz->addZoneId({10, 10, 7}, 5); srcCz->addZoneId({10, 10, 7}, 9); srcCz->addZoneId({11, 10, 7}, 5);

  SelectionService sel;
  sel.selectTile(srcMap.get(), {10, 10, 7});
  sel.selectTile(srcMap.get(), {11, 10, 7});
  CopyBuffer buf;
  ClipboardService clip(buf);
  require(clip.copy(srcMap.get(), sel) == 2, "Canary copy failed");

  auto dstMap = makeZonedMap(20, 20, OtbmVersion::V5, SpawnStorageMode::SplitMonsterNpc, ZoneSystems::kCanary);
  auto *dstCz = dstMap->getCanaryZoneStore();
  dstCz->addZone(1, "Arena");
  HistoryManager dstHist;
  SelectionService dstSel;
  ClipboardService::PasteOptions opts;
  opts.zone_payload = buf.getZonePayload();
  ClipboardService::commitTiles(buf.getTiles(), dstMap.get(), &dstSel, &dstHist, {19, 10, 7}, opts);
  const uint16_t bossDstId = dstCz->findZoneIdByName("Boss");
  require(bossDstId != 0 && bossDstId != 1 && dstCz->hasZoneId({19, 10, 7}, 1) &&
              dstCz->hasZoneId({19, 10, 7}, bossDstId) && !dstCz->hasDataAt({20, 10, 7}),
          "Cross-map Canary paste remap, auto-create, and OOB clipping failed");
  require(!dstHist.undo(dstMap.get(), nullptr, &dstSel).empty() &&
              !dstCz->hasDataAt({19, 10, 7}) && dstCz->findZoneIdByName("Boss") == 0,
          "Undo cross-map Canary paste failed");
  require(!dstHist.redo(dstMap.get(), nullptr, &dstSel).empty() &&
              dstCz->findZoneIdByName("Boss") == bossDstId && dstCz->hasZoneId({19, 10, 7}, bossDstId),
          "Redo cross-map Canary paste failed");

  // All-OOB Canary paste must return false and create zero orphan definitions.
  CanaryZoneStore oobStore;
  require(buf.getZonePayload() != nullptr &&
              !oobStore.applyClipboardPayload(*buf.getZonePayload(), {25, 25, 7}, false, 19, 19) &&
              oobStore.getZones().empty() && oobStore.empty(),
          "All-OOB Canary paste must not create orphan zone definitions");

  auto tfsMap = makeZonedMap(32, 32, OtbmVersion::V2, SpawnStorageMode::Unified, ZoneSystems::kTfs);
  addGrass(*tfsMap, {4, 4, 7}, ground);
  tfsMap->getTfsZoneStore()->addZoneId({4, 4, 7}, 12);
  SelectionService tfsSel;
  tfsSel.selectTile(tfsMap.get(), {4, 4, 7});
  HistoryManager tfsHist;
  MapEditingService editor;
  require(editor.moveItems(tfsMap.get(), tfsSel, tfsHist, 3, 2, 0) &&
              !tfsMap->getTfsZoneStore()->hasDataAt({4, 4, 7}) &&
              tfsMap->getTfsZoneStore()->hasZoneId({7, 6, 7}, 12), "TFS moveItems failed");

  {
    auto tgt = makeZonedMap(40, 40, OtbmVersion::V5, SpawnStorageMode::SplitMonsterNpc, ZoneSystems::kCanary);
    tgt->getCanaryZoneStore()->addZone(1, "Arena");
    EditorSession sess(std::make_unique<MapInstance>(std::move(tgt)), 1);
    require(TestSupport::runMergeForTest(sess, *srcMap, {{5, 5, 0}, true}).success,
            "Canary merge failed");
    const auto *mcz = sess.getMap()->getCanaryZoneStore();
    const uint16_t mergedBoss = mcz->findZoneIdByName("Boss");
    require(mergedBoss != 0 && mcz->hasZoneId({15, 15, 7}, 1) &&
                mcz->hasZoneId({15, 15, 7}, mergedBoss), "Canary merge remap failed");
  }
  {
    auto tgt = makeZonedMap(40, 40, OtbmVersion::V2, SpawnStorageMode::Unified, ZoneSystems::kTfs);
    EditorSession sess(std::make_unique<MapInstance>(std::move(tgt)), 2);
    require(TestSupport::runMergeForTest(sess, *tfsMap, {{2, 3, 0}, true}).success &&
                sess.getMap()->getTfsZoneStore()->hasZoneId({9, 9, 7}, 12), "TFS merge failed");
  }

  ConfigService cfg;
  cfg.setConfigPath(root / "config.toml");
  ClientVersionRegistry versions; RecentLocationsService recent;
  MapTabManager tabs; BrushRegistry brushes;
  TilesetService tilesets(brushes);
  AppLogic::OperationCoordinator op_coord;
  MapOperationHandler ops(cfg, versions, recent, tabs, brushes, tilesets, op_coord);
  const auto codecs = ZoneCodecRegistry::createDefault();

  MapEditor::Domain::NewMapConfig canaryCfg;
  canaryCfg.map_name = "empty_canary"; canaryCfg.map_width = 64; canaryCfg.map_height = 64;
  canaryCfg.otbm_version = static_cast<uint32_t>(OtbmVersion::V2);
  canaryCfg.format_profile = MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = otbmVersionFromRaw(canaryCfg.otbm_version),
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .zone_system_id = std::string(ZoneSystems::kCanary)};
  const fs::path canaryPath = root / "empty_canary.otbm";
  require(ops.createAndSaveNewMap(canaryCfg, canaryPath) && fs::exists(root / "empty_canary-zones.xml"),
          "Empty Canary createAndSaveNewMap must write -zones.xml");
  const auto canaryHdr = OtbmReader::readHeader(canaryPath);
  const auto detected =
      MapFormatDetector::detect(
          FormatDetectionInput{.otbm_path = canaryPath, .header = canaryHdr},
          codecs)
          .toProfile();
  require(canaryHdr.success && canaryHdr.version.has_ext_zone_file &&
              detected.zone_system_id == ZoneSystems::kCanary, "Empty Canary self-description failed");

  MapEditor::Domain::NewMapConfig tfsCfg = canaryCfg;
  tfsCfg.map_name = "empty_tfs";
  tfsCfg.format_profile = MapFormatProfile{
      .otbm_version = otbmVersionFromRaw(tfsCfg.otbm_version),
      .spawn_mode = SpawnStorageMode::Unified,
      .zone_system_id = std::string(ZoneSystems::kTfs)};
  require(ops.createAndSaveNewMap(tfsCfg, root / "empty_tfs.otbm") &&
              !fs::exists(root / "empty_tfs-zones.xml"), "Empty TFS map must not emit -zones.xml");

  // Wave 4-D: createAndSaveNewMap applies full 3-axis MapFormatProfile (GZIP + Canary 4.4 default)
  MapEditor::Domain::NewMapConfig gzCanaryCfg;
  gzCanaryCfg.map_name = "empty_canary_gz";
  gzCanaryCfg.map_width = 64;
  gzCanaryCfg.map_height = 64;
  gzCanaryCfg.otbm_version = Domain::toRawOtbmVersion(OtbmVersion::V5);
  gzCanaryCfg.items_major = 0;
  gzCanaryCfg.items_minor = 0;
  gzCanaryCfg.format_profile = MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V5,
      .compress_gzip = true,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .spawn_codec_id = std::string(Domain::SpawnCodecs::kCanarySplit),
      .zone_system_id = std::string(ZoneSystems::kCanary),
      .fluid_mapping = Domain::FluidMapping::Canary,
  };
  const fs::path gzCanaryPath = root / "empty_canary_gz.otbm";
  require(ops.createAndSaveNewMap(gzCanaryCfg, gzCanaryPath),
          "createAndSaveNewMap for GZIP Canary profile must succeed");
  const auto gzCanaryHdr = OtbmReader::readHeader(gzCanaryPath);
  require(gzCanaryHdr.success && gzCanaryHdr.is_compressed &&
              gzCanaryHdr.version.client_version_major == 4u &&
              gzCanaryHdr.version.client_version_minor == 4u,
          "createAndSaveNewMap must persist GZIP compression and Canary default items 4.4");

  // Direct immediate save through MapOperationHandler::handleSaveMap() (zero Pre-Save Gate modal)
  ClientVersionManager vm;
  ClientVersion canaryCv(1, 1525, "15.25", 4);
  canaryCv.setOtbMajor(4);
  canaryCv.setDataSource(Domain::ItemDataSource::Protobuf);
  versions.addClient(canaryCv);
  vm.setWorkspaceMappingIntent(*gzCanaryCfg.format_profile);
  ops.setClientVersionManager(&vm);

  // ADR-05: Uncompressed Canary workspace accepts GZIP Canary map
  MapFormatProfile canaryIntent = *gzCanaryCfg.format_profile;
  canaryIntent.compress_gzip = false;
  vm.setWorkspaceMappingIntent(canaryIntent);
  require(gzCanaryCfg.format_profile->isSecondMapCompatibleWith(canaryIntent),
          "ADR-05: GZIP Canary map must coexist with uncompressed Canary workspace");

  auto directMap = std::make_unique<ChunkedMap>();
  directMap->createNew(64, 64, 1525, Domain::toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  directMap->setFormatProfile(canaryIntent);
  const fs::path directPath = root / "direct_save.otbm";
  directMap->setFilename(directPath.u8string().empty() ? "" : std::string(reinterpret_cast<const char *>(directPath.u8string().data()), directPath.u8string().size()));
  tabs.openMap(std::move(directMap), directPath);
  tabs.getActiveSession()->setModified(true);

  ops.handleSaveMap();
  for (int i = 0; i < 3000 && op_coord.isRunning(); ++i) {
    op_coord.tick();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  require(!op_coord.isRunning(), "OperationCoordinator failed to finish");
  require(fs::exists(directPath) && !tabs.getActiveSession()->isModified(),
          "handleSaveMap must save immediately and clear dirty flag without any pre-save gate modal");
}

void testSpawnBrushShiftDragAndPreview(const ItemType &ground) {
  auto map = makeZonedMap(40, 40, OtbmVersion::V2, SpawnStorageMode::Unified, ZoneSystems::kNone);
  for (int32_t y = 8; y <= 28; ++y)
    for (int32_t x = 8; x <= 28; ++x) addGrass(*map, {x, y, 7}, ground);
  HistoryManager hist; BrushSettingsService settings; BrushController bc;
  bc.setBrushSettingsService(&settings);
  bc.initialize(map.get(), &hist, nullptr);
  ::TestHarness::setTestBrush(bc, bc.getSpawnBrush());

  // Decision #3 Option B: Plain drag WITHOUT Shift places single default-radius spawn.
  runStroke(bc, 0, false, {10, 10, 7}, {15, 15, 7});
  require(map->getTile({10, 10, 7})->getSpawn() != nullptr &&
              map->getTile({10, 10, 7})->getSpawn()->radius == Config::Spawn::DEFAULT_RADIUS &&
              map->getTile({15, 15, 7})->getSpawn() == nullptr,
          "Plain LPM drag without Shift must place one default-radius spawn only");

  // Shift+Drag resizes via Redux SpawnRect formula: center=midpoint, radius=((dx/2)+(dy/2))/2.
  runStroke(bc, Modifiers::Shift, false, {14, 18, 7}, {26, 22, 7});
  require(map->getTile({14, 18, 7})->getSpawn() == nullptr &&
              map->getTile({20, 20, 7})->getSpawn() != nullptr &&
              map->getTile({20, 20, 7})->getSpawn()->radius == 4,
          "Shift+Drag SpawnRect failed");

  // Esc cancel during Shift+Drag creates no spawn.
  bc.beginStroke(Modifiers::Shift, false);
  bc.continueStroke({12, 22, 7}); bc.continueStroke({16, 26, 7});
  bc.cancelStroke();
  require(map->getTile({12, 22, 7})->getSpawn() == nullptr, "cancelStroke placed spawn");

  // SpawnPreviewProvider marks occupied tile invalid and free tile valid.
  SpawnPreviewProvider preview(&settings, map.get());
  preview.updateCursorPosition({10, 10, 7});
  preview.prepare();
  require(!preview.getTiles().empty() && preview.getTiles().front().is_invalid, "Occupied preview valid");
  preview.updateCursorPosition({12, 22, 7});
  preview.prepare();
  require(!preview.getTiles().empty() && !preview.getTiles().front().is_invalid, "Free preview invalid");

  // Ctrl+Drag erase clears spawns along Bresenham line without skipping midpoint.
  map->getTile({15, 15, 7})->setSpawn(std::make_unique<Spawn>(Position{15, 15, 7}, 2));
  runStroke(bc, 0, true, {10, 10, 7}, {20, 20, 7});
  require(!map->getTile({10, 10, 7})->hasSpawn() && !map->getTile({15, 15, 7})->hasSpawn() &&
              !map->getTile({20, 20, 7})->hasSpawn(), "Ctrl+Drag Bresenham erase failed");

  // Separate NpcSpawnBrush + P0-10 large radius (> 30) + TFS hide/auto-switch
  auto splitMap = makeZonedMap(200, 200, OtbmVersion::V5,
                               SpawnStorageMode::SplitMonsterNpc,
                               ZoneSystems::kCanary);
  bc.initialize(splitMap.get(), &hist, nullptr);
  require(bc.mapUsesSplitSpawns() &&
              UI::isBuiltinToolVisible(&bc, UI::BuiltinToolKind::NpcSpawn),
          "Split map must report mapUsesSplitSpawns=true and show NpcSpawn tool");
  ::TestHarness::setTestBrush(bc, bc.getNpcSpawnBrush());
  // Shift+Drag across 120 tiles -> radius=60 (exceeds old MAX_RADIUS=30!)
  runStroke(bc, Modifiers::Shift, false, {40, 40, 7}, {160, 160, 7});
  const Tile *largeNpcTile = splitMap->getTile({100, 100, 7});
  require(largeNpcTile && largeNpcTile->hasSpawn() &&
              largeNpcTile->getSpawn()->isNpcOnly() &&
              largeNpcTile->getSpawn()->radius == 0 &&
              largeNpcTile->getSpawn()->npc_radius == 60,
          "NpcSpawnBrush Shift+Drag must create NPC-only spawn with radius 60 (> 30)");
  require(Domain::hasCoveringSpawn(*splitMap, {155, 155, 7}, true) &&
              !Domain::hasCoveringSpawn(*splitMap, {155, 155, 7}, false),
          "P0-07/P0-10: Large radius-60 NPC spawn must cover NPCs at dx=55 and NOT Monsters");
  SpawnPreviewProvider npcPreview(&settings, splitMap.get(), true);
  npcPreview.updateCursorPosition({100, 100, 7});
  npcPreview.prepare();
  require(!npcPreview.getTiles().empty() &&
              npcPreview.getTiles().front().spawn_is_npc &&
              npcPreview.getTiles().front().is_invalid,
          "NPC spawn preview on occupied NPC spawn must mark spawn_is_npc=true and invalid");
  // Monster SpawnBrush can still merge onto the exact same center tile!
  ::TestHarness::setTestBrush(bc, bc.getSpawnBrush());
  require(bc.applyBrush({100, 100, 7}),
          "Monster SpawnBrush must merge cleanly onto existing NPC-only spawn center");
  require(largeNpcTile->getSpawn()->hasMonsters() &&
              largeNpcTile->getSpawn()->hasNpcs() &&
              largeNpcTile->getSpawn()->npc_radius == 60,
          "Merged dual spawn must keep both Monster and NPC radii");
  // Ctrl+Click with NpcSpawnBrush strips ONLY NPC kind, keeping Monster spawn intact!
  ::TestHarness::setTestBrush(bc, bc.getNpcSpawnBrush());
  require(bc.eraseBrush({100, 100, 7}), "NpcSpawnBrush erase on dual spawn failed");
  require(largeNpcTile->hasSpawn() && largeNpcTile->getSpawn()->isMonsterOnly() &&
              largeNpcTile->getSpawn()->npc_radius == 0,
          "NpcSpawnBrush erase on dual spawn must strip ONLY NPC kind");
  // Switching active tab to a TFS unified map must auto-switch away from NpcSpawnBrush
  // and completely hide NpcSpawn tool in UI!
  bc.initialize(map.get(), &hist, nullptr);
  require(!bc.mapUsesSplitSpawns() &&
              !UI::isBuiltinToolVisible(&bc, UI::BuiltinToolKind::NpcSpawn) &&
              bc.getSelectedBrush() == bc.getSpawnBrush(),
          "Switching from Split to Unified TFS map must hide NpcSpawn tool and auto-switch away from NpcSpawnBrush");
}

void testSpawnValidatorService(const fs::path &root, const ItemType &ground) {
  const fs::path xmlPath = root / "creatures.xml";
  {
    std::ofstream out(xmlPath);
    out << "<creatures><creature name=\"Orc\" type=\"monster\" looktype=\"5\"/>"
        << "<creature name=\"Frodo\" type=\"npc\" looktype=\"128\"/></creatures>\n";
  }
  ClientDataService clientData;
  require(clientData.loadCreatureData(xmlPath), "Failed to load temp creatures.xml");

  auto map = makeZonedMap(40, 40, OtbmVersion::V2, SpawnStorageMode::Unified, ZoneSystems::kNone);
  HistoryManager hist;
  const Position s1{10, 10, 7}, s2{30, 30, 7};
  addGrass(*map, s1, ground)->setSpawn(std::make_unique<Spawn>(s1, 2));
  addGrass(*map, {10, 11, 7}, ground)->setCreature(std::make_unique<Creature>("Orc", 0, 2, false));
  addGrass(*map, {11, 10, 7}, ground)->setCreature(std::make_unique<Creature>("GhostMob", 60, 2, false));
  addGrass(*map, {11, 11, 7}, ground)->setCreature(std::make_unique<Creature>("Frodo", 60, 2, false));
  auto *pzTile = addGrass(*map, {9, 10, 7}, ground);
  pzTile->setFlags(TileFlag::ProtectionZone);
  pzTile->setCreature(std::make_unique<Creature>("Orc", 60, 2, false));
  map->getOrCreateTile({9, 11, 7})->setCreature(std::make_unique<Creature>("Orc", 60, 2, false));
  map->getOrCreateTile(s2)->setSpawn(std::make_unique<Spawn>(s2, 1));

  const auto issues = SpawnValidatorService::scanMap(*map, &clientData);
  auto hasType = [&](SpawnIssueType t) {
    for (const auto &iss : issues) if (iss.type == t) return true;
    return false;
  };
  require(hasType(SpawnIssueType::InvalidSpawntime) && hasType(SpawnIssueType::UnknownCreature) &&
              hasType(SpawnIssueType::KindMismatch) && hasType(SpawnIssueType::BlockedTile) &&
              hasType(SpawnIssueType::EmptyTile) && hasType(SpawnIssueType::UnwalkableZone),
          "SpawnValidatorService must detect all 6 runtime issue types");
  SpawnIssue missingProbe; missingProbe.type = SpawnIssueType::MissingTile;
  require(missingProbe.typeLabel() == "Missing Tile", "MissingTile label mismatch");

  // P1-04: Split-map total explicit weight=0 must be flagged as InvalidWeight
  {
    auto splitValMap = makeZonedMap(32, 32, OtbmVersion::V5,
                                    SpawnStorageMode::SplitMonsterNpc,
                                    ZoneSystems::kCanary);
    addGrass(*splitValMap, {10, 10, 7}, ground)
        ->setSpawn(std::make_unique<Spawn>(Position{10, 10, 7}, 2,
                                           SpawnKind::Monster, 0));
    auto zeroW = std::make_unique<Creature>("Orc", 60, 2, false);
    zeroW->weight = 0u;
    splitValMap->getTile({10, 10, 7})->setMonster(std::move(zeroW));
    const auto wIssues = SpawnValidatorService::scanMap(*splitValMap, &clientData);
    bool sawInvalidWeight = false;
    for (const auto &wi : wIssues) {
      if (wi.type == SpawnIssueType::InvalidWeight &&
          wi.typeLabel() == "Invalid Weight") {
        sawInvalidWeight = true;
      }
    }
    require(sawInvalidWeight,
            "P1-04: SpawnValidatorService must flag total explicit weight=0 as InvalidWeight");
  }

  for (const auto &iss : issues) {
    if (iss.type == SpawnIssueType::InvalidSpawntime) {
      require(SpawnValidatorService::fixSpawntimeIssue(*map, &hist, iss, 60) &&
                  map->getTile({10, 11, 7})->getCreature()->spawn_time == 60 &&
                  !hist.undo(map.get()).empty() &&
                  map->getTile({10, 11, 7})->getCreature()->spawn_time == 0,
              "fixSpawntimeIssue + undo failed");
      break;
    }
  }
  require(SpawnValidatorService::fixAllSpawntimeIssues(
              *map, &hist, issues, Config::Spawn::MIN_SPAWN_TIME, Config::Spawn::MAX_SPAWN_TIME) == 1 &&
              map->getTile({10, 11, 7})->getCreature()->spawn_time == Config::Spawn::MIN_SPAWN_TIME,
          "fixAllSpawntimeIssues failed");

  for (const auto &iss : issues) {
    if (iss.type == SpawnIssueType::UnknownCreature) {
      require(SpawnValidatorService::removeIssue(*map, &hist, iss) &&
                  !map->getTile({11, 10, 7})->hasCreature() &&
                  !hist.undo(map.get()).empty() && map->getTile({11, 10, 7})->hasCreature(),
              "removeIssue + undo failed");
      break;
    }
  }
  require(SpawnValidatorService::removeIssues(*map, &hist, issues) >= 5 &&
              !map->getTile(s2)->hasSpawn() && !map->getTile({11, 10, 7})->hasCreature() &&
              !hist.undo(map.get()).empty() && map->getTile(s2)->hasSpawn() &&
              map->getTile({11, 10, 7})->hasCreature(), "Bulk removeIssues + undo failed");
}

void testHotkeysViewSettingsAndMultiTabReset() {
  const auto defaults = HotkeyRegistry::createDefaults();
  for (const char *id : {Actions::SHOW_ZONES, Actions::SHOW_WAYPOINTS, Actions::PALETTE_HOUSE,
                         Actions::PALETTE_TOWN, Actions::PALETTE_WAYPOINT}) {
    require(defaults.findByAction(id) != nullptr, std::string("Missing default hotkey: ") + id);
  }
  require(HotkeyRegistry::formatShortcut(*defaults.findByAction(Actions::SHOW_ZONES)) == "Shift+Z" &&
              HotkeyRegistry::formatShortcut(*defaults.findByAction(Actions::SHOW_WAYPOINTS)) == "Shift+W",
          "SHOW_ZONES / SHOW_WAYPOINTS default shortcuts mismatch");

  for (const fs::path &cand : {fs::path("data/hotkeys.toml"), fs::path("../data/hotkeys.toml")}) {
    if (fs::exists(cand)) {
      HotkeyBindingMap fileMap;
      require(HotkeyTomlReader::load(cand, fileMap) && fileMap.contains(Actions::SHOW_ZONES) &&
                  fileMap.contains(Actions::SHOW_WAYPOINTS) && fileMap.contains(Actions::PALETTE_HOUSE) &&
                  fileMap.contains(Actions::PALETTE_TOWN) && fileMap.contains(Actions::PALETTE_WAYPOINT),
              "data/hotkeys.toml missing required bindings");
      break;
    }
  }

  ViewSettings vs; vs.show_zones = false; vs.always_show_zones = true;
  require(!vs.show_zones && vs.always_show_zones, "show_zones must stay decoupled");
  using MapEditor::Rendering::ZoneOverlay;
  require(!ZoneOverlay::shouldRender({.map_has_zones = false,
                                      .show_zones = true,
                                      .is_zone_brush_active = true,
                                      .show_as_minimap = false},
                                     1.0f),
          "No-zone map must hide ZoneOverlay");
  require(ZoneOverlay::shouldRender({.map_has_zones = true,
                                     .show_zones = true,
                                     .is_zone_brush_active = false,
                                     .show_as_minimap = false},
                                    1.0f),
          "show_zones=true must render");
  require(!ZoneOverlay::shouldRender({.map_has_zones = true,
                                      .show_zones = vs.show_zones,
                                      .is_zone_brush_active = false,
                                      .show_as_minimap = false},
                                     1.0f),
          "always_show_zones=true must not force ZoneOverlay when show_zones=false");
  require(ZoneOverlay::shouldRender({.map_has_zones = true,
                                     .show_zones = false,
                                     .is_zone_brush_active = true,
                                     .show_as_minimap = false},
                                    1.0f),
          "Active ZoneBrush must render");
  require(!ZoneOverlay::shouldRender({.map_has_zones = true,
                                      .show_zones = true,
                                      .is_zone_brush_active = true,
                                      .show_as_minimap = true},
                                     1.0f),
          "Minimap mode must hide ZoneOverlay");
  require(!ZoneOverlay::shouldRender({.map_has_zones = true,
                                      .show_zones = true,
                                      .is_zone_brush_active = true,
                                      .show_as_minimap = false},
                                     0.05f) &&
              ZoneOverlay::shouldRender({.map_has_zones = true,
                                         .show_zones = true,
                                         .is_zone_brush_active = false,
                                         .show_as_minimap = false},
                                        0.1f),
          "Zoom < 0.1f LOD cutoff failed");

  BrushController bc;
  bc.getHouseBrush()->setHouseId(42);
  bc.getHouseExitBrush()->setHouseId(42);
  bc.getWaypointBrush()->setWaypointName("NorthGate");
  bc.getZoneBrush()->setZoneId(7, "Boss");
  bool pickCancelled = false;
  bc.getTownTempleBrush()->beginPickMode([](const Position &) {}, [&]() { pickCancelled = true; });
  ::TestHarness::setTestBrush(bc, bc.getTownTempleBrush());
  AppLogic::CanvasModeCoordinator{bc}.resetMapScopedBrushState();
  require(bc.getHouseBrush()->getHouseId() == 0 && bc.getHouseExitBrush()->getHouseId() == 0 &&
              bc.getWaypointBrush()->getWaypointName().empty() && bc.getZoneBrush()->getZoneId() == 0 &&
              !bc.getTownTempleBrush()->isPickMode() && pickCancelled,
          "resetMapScopedBrushState failed");
}

} // namespace

TME_TEST_MAIN(TechnicalZoneSpawnTests) {
  try {
    TempDirGuard tmp;
    const ItemType ground = makeGroundType();
    testCanaryStoreToolBrushAndPreview(ground);
    testTfsOverlayDedupAndCleanup(ground);
    testZoneClipboardMoveMergeAndStartupProfile(tmp.dir, ground);
    testSpawnBrushShiftDragAndPreview(ground);
    testSpawnValidatorService(tmp.dir, ground);
    testHotkeysViewSettingsAndMultiTabReset();
    std::cout << "TechnicalZoneSpawnTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TechnicalZoneSpawnTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
