#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TownTempleBrush.h"
#include "Brushes/Types/WaypointBrush.h"
#include "Core/Config.h"
#include "Core/TileIndicatorTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/BrushSettingsService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/IPreviewProvider.h"
#include "Tests/TestEntry.h"

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::Brushes;
namespace fs = std::filesystem;

void require(bool cond, const std::string &msg) {
  if (!cond) throw std::runtime_error(msg);
}

struct ScopedTempDir {
  fs::path path;
  explicit ScopedTempDir(const char *name) : path(fs::temp_directory_path() / name) {
    std::error_code ec;
    fs::remove_all(path, ec);
    fs::create_directories(path, ec);
  }
  ~ScopedTempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

struct TestItems {
  ItemDefinitionStore store;
  const ItemType *ground = nullptr;
  const ItemType *plain = nullptr;
  const ItemType *fluid = nullptr;
  const ItemType *stackable = nullptr;
  const ItemType *rune = nullptr;
  const ItemType *border = nullptr;

  TestItems() {
    ItemType g; g.server_id = 100; g.client_id = 100; g.group = ItemGroup::Ground;
    ItemType p; p.server_id = 200; p.client_id = 200;
    ItemType f; f.server_id = 300; f.client_id = 300; f.group = ItemGroup::Fluid;
    ItemType s; s.server_id = 400; s.client_id = 400; s.flags = ItemFlag::Stackable;
    ItemType r; r.server_id = 500; r.client_id = 500; r.charges = 3;
    ItemType b; b.server_id = 701; b.client_id = 701;
    b.flags = ItemFlag::AlwaysOnBottom; b.always_on_top_order = 1;
    store.setItems({g, p, f, s, r, b});
    ground = store.getItemTypeByServerId(100);
    plain = store.getItemTypeByServerId(200);
    fluid = store.getItemTypeByServerId(300);
    stackable = store.getItemTypeByServerId(400);
    rune = store.getItemTypeByServerId(500);
    border = store.getItemTypeByServerId(701);
  }
};

struct TestEnv {
  ChunkedMap map;
  HistoryManager hist;
  BrushRegistry reg;
  Services::BrushSettingsService settings;
  BrushController bc;

  TestEnv() {
    map.createNew(64, 64, 1098, 2, 3, 57);
    settings.setStandardSize(0);
    bc.setBrushRegistry(&reg);
    bc.setBrushSettingsService(&settings);
    bc.initialize(&map, &hist, nullptr);
  }
};

Tile *addGroundTile(ChunkedMap &map, const TestItems &fx, const Position &pos) {
  Tile *t = map.getOrCreateTile(pos);
  auto g = std::make_unique<Item>(100);
  g->setType(fx.ground);
  t->setGround(std::move(g));
  return t;
}

Item *addTypedItem(Tile &tile, uint32_t sid, const ItemType *type, uint16_t count = 1) {
  auto item = std::make_unique<Item>(sid, count);
  item->setType(type);
  Item *raw = item.get();
  tile.addItem(std::move(item));
  return raw;
}

GroundBrush *registerTestGroundBrush(BrushRegistry &reg) {
  auto gb = std::make_unique<GroundBrush>("TestGrass", 100, reg);
  gb->addGroundItem(100, 10);
  BorderBlock block;
  block.addItem(EdgeType::N, 701, 1);
  GroundBrush::BorderRule rule;
  rule.block = std::move(block);
  gb->addBorderRule(std::move(rule));
  auto *ptr = gb.get();
  reg.addBrush(std::move(gb));
  return ptr;
}

void testUndoRedoAndItemSpecialAttributes(const TestItems &fx) {
  Item attrItem(200);
  attrItem.setText("hello");
  require(attrItem.isComplex() && attrItem.hasSpecialAttributes(), "Text must mark item special");
  attrItem.setText("");
  require(!attrItem.isComplex() && !attrItem.hasSpecialAttributes() && !attrItem.hasExtendedAttributes(),
          "Clearing text must restore plain state");
  attrItem.setDoorId(7);
  require(attrItem.isComplex() && attrItem.hasSpecialAttributes(), "Door ID must mark item special");
  attrItem.setDoorId(0);
  attrItem.setDescription("desc");
  attrItem.setDescription("");
  attrItem.setDepotId(2);
  attrItem.setDepotId(0);
  require(!attrItem.isComplex() && !attrItem.hasSpecialAttributes(),
          "Clearing door/description/depot must restore plain state");

  TestEnv env;
  env.settings.setAutoBorder(true);
  env.settings.setEraserLeaveUniqueItems(true);
  const Position pos{10, 10, 7};
  Tile *tile = addGroundTile(env.map, fx, pos);
  addTypedItem(*tile, 200, fx.plain, 1);
  addTypedItem(*tile, 300, fx.fluid, 0);
  addTypedItem(*tile, 400, fx.stackable, 100);
  addTypedItem(*tile, 500, fx.rune, 1)->setCharges(3);

  env.hist.beginOperation("Add temp", ActionType::Draw);
  env.hist.recordTileBefore(pos, tile);
  addTypedItem(*tile, 200, fx.plain, 1);
  env.hist.endOperation(&env.map);
  require(!env.hist.undo(&env.map, &fx.store).empty(), "Undo failed");
  require(!env.hist.redo(&env.map, &fx.store).empty(), "Redo failed");

  Tile *restored = env.map.getTile(pos);
  require(restored && restored->hasGround(), "Restored tile missing");
  require(!restored->getGround()->isComplex() && !restored->getGround()->hasSpecialAttributes(),
          "Undo/redo must not poison plain ground with extended_");
  for (const auto &it : restored->getItems()) {
    require(!it->hasSpecialAttributes(), "Plain/fluid/stack/rune must not be special after undo/redo");
    if (it->getServerId() == 200) {
      require(!it->isComplex(), "Plain item must remain !isComplex() after undo/redo");
    }
  }

  ::TestHarness::setTestBrush(env.bc, env.bc.getEraserBrush());
  require(env.bc.applyBrush(pos), "Eraser normal draw after undo/redo failed");
  restored = env.map.getTile(pos);
  require(restored && restored->hasGround() && restored->getItemCount() == 0,
          "Eraser draw must remove plain, fluid, stackable, and charged rune items");
  require(env.bc.eraseBrush(pos), "Eraser Ctrl super-undraw after undo/redo failed");
  require(env.map.getTile(pos) == nullptr, "Super-undraw must remove plain ground and prune tile");
  std::cout << "[PASS] Undo/Redo -> EraserBrush & Item special attributes\n";
}

void testEraserLeaveUniqueFalse(const TestItems &fx) {
  TestEnv env;
  registerTestGroundBrush(env.reg);
  require(env.reg.isRegisteredBorderItem(701), "Border item 701 must be registered");
  env.settings.setAutoBorder(false);

  const Position pos{12, 12, 7};
  Tile *tile = addGroundTile(env.map, fx, pos);
  tile->getGround()->setActionId(50);
  addTypedItem(*tile, 701, fx.border);
  addTypedItem(*tile, 200, fx.plain)->setActionId(99);

  env.settings.setEraserLeaveUniqueItems(true);
  ::TestHarness::setTestBrush(env.bc, env.bc.getEraserBrush());
  require(!env.bc.applyBrush(pos), "leaveUnique=true normal erase must preserve border and complex item");
  require(tile->getItemCount() == 2 && tile->hasGround(), "leaveUnique=true modified protected tile");

  env.settings.setEraserLeaveUniqueItems(false);
  require(env.bc.applyBrush(pos), "leaveUnique=false normal erase must remove border and complex item");
  require(tile->getItemCount() == 0 && tile->hasGround(), "Normal erase must keep ground");
  require(env.bc.eraseBrush(pos), "leaveUnique=false Ctrl super-undraw must remove complex ground");
  require(env.map.getTile(pos) == nullptr, "Empty tile must prune after super-undrawing complex ground");
  std::cout << "[PASS] EraserBrush leaveUnique=false parity\n";
}

void testEraserAutoBorderFalseVoidAndPrune(const TestItems &fx) {
  TestEnv env;
  env.settings.setAutoBorder(false);
  env.settings.setStandardSize(1);
  ::TestHarness::setTestBrush(env.bc, env.bc.getEraserBrush());

  require(!env.bc.applyBrush({20, 20, 7}), "Void erase must return false");
  env.bc.beginStroke(0, false);
  env.bc.continueStroke({20, 20, 7});
  env.bc.continueStroke({22, 20, 7});
  require(!env.bc.endStroke(), "Void erase drag must not commit");
  require(env.map.getTileCount() == 0, "auto_border=false erase on void must not allocate ghost tiles");

  env.settings.setStandardSize(0);
  const Position pos{25, 25, 7};
  addGroundTile(env.map, fx, pos);
  require(env.bc.eraseBrush(pos), "auto_border=false Ctrl erase failed");
  require(env.map.getTile(pos) == nullptr, "auto_border=false Ctrl erase must prune empty tile shell");
  std::cout << "[PASS] EraserBrush auto_border=false void guard & pruning\n";
}

void testMetadataTilePreservationAndOtbmRoundTrip(const TestItems &fx) {
  ScopedTempDir tmp("tme_tech_eraser_nav_otbm");
  const auto codecs = IO::ZoneCodecRegistry::createDefault();

  TestEnv env;
  env.map.createNew(64, 64, 1525, 4, 0, 0);
  env.map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V5,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .zone_system_id = "canary"});
  env.map.setZoneStore(std::make_unique<CanaryZoneStore>());
  env.map.addZone(1, "BossRoom");
  GroundBrush *gb = registerTestGroundBrush(env.reg);
  env.settings.setAutoBorder(true);

  const Position pCanary{10, 10, 7}, pNeighbor{11, 10, 7};
  const Position pWp{14, 10, 7}, pTown{18, 10, 7}, pPlain{22, 10, 7};
  for (const auto &p : {pCanary, pNeighbor, pWp, pTown, pPlain}) addGroundTile(env.map, fx, p);
  env.map.getCanaryZoneStore()->addZoneId(pCanary, 1);
  require(env.map.upsertWaypoint("LoadedWP", pWp), "upsertWaypoint failed");
  require(env.map.getTile(pWp)->getWaypointBrushId() == InvalidBrushId, "Expected InvalidBrushId");
  env.map.addTown(1, "Thais", pTown);

  ::TestHarness::setTestBrush(env.bc, env.bc.getEraserBrush());
  for (const auto &p : {pCanary, pWp, pTown, pPlain}) {
    require(env.bc.eraseBrush(p), "Eraser super-undraw failed");
  }
  require(env.map.getTile(pPlain) == nullptr, "Plain empty tile must be pruned");
  require(env.map.getTile(pCanary) && env.map.getCanaryZoneStore()->hasZoneId(pCanary, 1),
          "Canary zone tile shell must be preserved");
  require(env.map.getTile(pWp) && env.map.getWaypointAt(pWp) != nullptr,
          "Loaded waypoint tile shell must be preserved");
  require(env.map.getTile(pTown) && env.map.getTown(1)->temple_position == pTown,
          "Town temple tile shell must be preserved");

  IO::OtbmWriteOptions opts;
  opts.zone_codecs = &codecs;
  const fs::path canaryFile = tmp.path / "canary.otbm";
  const auto wr = IO::OtbmWriter::write(canaryFile, env.map, IO::OtbmVersion::V5, &fx.store,
                                        IO::OtbmConversionMode::None, Domain::OtbmWriteTarget::Otbm,
                                        nullptr, opts);
  require(wr.success, "Canary OTBM write failed: " + wr.error);
  const auto rd = IO::OtbmReader::read(canaryFile, &fx.store, nullptr, &codecs);
  require(rd.success && rd.map != nullptr, "Canary OTBM read failed: " + rd.error);
  require(rd.map->getCanaryZoneStore() && rd.map->getCanaryZoneStore()->hasZoneId(pCanary, 1),
          "Canary zone lost across OTBM round-trip");
  require(rd.map->getWaypointAt(pWp) && rd.map->getWaypointAt(pWp)->name == "LoadedWP",
          "Waypoint lost across OTBM round-trip");
  require(rd.map->getTown(1) && rd.map->getTown(1)->temple_position == pTown,
          "Town lost across OTBM round-trip");

  // TFS map: GroundBrush Ctrl-erase via AutoborderEngine preserves TFS zone shell.
  ChunkedMap tfsMap;
  tfsMap.createNew(64, 64, 1098, 2, 3, 57);
  tfsMap.setFormatProfile(MapFormatProfile{
      .otbm_version = OtbmVersion::V3,
      .spawn_mode = SpawnStorageMode::Unified,
      .zone_system_id = "tfs"});
  tfsMap.setZoneStore(std::make_unique<TfsZoneStore>());
  const Position pTfs{10, 12, 7};
  addGroundTile(tfsMap, fx, pTfs);
  tfsMap.getTfsZoneStore()->addZoneId(pTfs, 3);

  HistoryManager tfsHist;
  env.bc.initialize(&tfsMap, &tfsHist, nullptr);
  ::TestHarness::setTestBrush(env.bc, gb);
  require(env.bc.eraseBrush(pTfs), "GroundBrush Ctrl-erase on TFS zone tile failed");
  require(tfsMap.getTile(pTfs) && tfsMap.getTfsZoneStore()->hasZoneId(pTfs, 3),
          "GroundResolver must preserve TFS zone tile shell");

  const fs::path tfsFile = tmp.path / "tfs.otbm";
  const auto tfsWr = IO::OtbmWriter::write(tfsFile, tfsMap, IO::OtbmVersion::V3, &fx.store,
                                           IO::OtbmConversionMode::None, Domain::OtbmWriteTarget::Otbm,
                                           nullptr, opts);
  require(tfsWr.success, "TFS OTBM write failed: " + tfsWr.error);
  const auto tfsRd = IO::OtbmReader::read(tfsFile, &fx.store, nullptr, &codecs);
  require(tfsRd.success && tfsRd.map && tfsRd.map->getTfsZoneStore() &&
              tfsRd.map->getTfsZoneStore()->hasZoneId(pTfs, 3),
          "TFS zone lost across OTBM round-trip");
  std::cout << "[PASS] Metadata tile-shell preservation & OTBM round-trip\n";
}

void testEraserNeedBordersAndLivePreview(const TestItems &fx) {
  TestEnv env;
  env.settings.setAutoBorder(true);
  env.settings.setPreviewBorder(true);
  require(env.bc.getEraserBrush()->needBorders(), "EraserBrush::needBorders() must be true");

  const Position pos{10, 10, 7};
  Tile *tile = addGroundTile(env.map, fx, pos);
  addTypedItem(*tile, 200, fx.plain);

  Services::Preview::BrushPreviewFactory factory;
  auto provider = factory.createProvider(env.bc.getEraserBrush(), &env.settings, &env.map, &env.reg, nullptr);
  require(dynamic_cast<Services::Preview::AutoborderBrushPreviewProvider *>(provider.get()) != nullptr,
          "EraserBrush must create AutoborderBrushPreviewProvider when borders enabled");

  provider->updateCursorPosition(pos);
  provider->updateModifiers(0);
  provider->prepare();
  const auto normalTiles = provider->getTiles();
  require(normalTiles.size() == 1 && normalTiles[0].items.size() == 1 &&
              normalTiles[0].items[0].itemId == 100 && normalTiles[0].zone_color != 0,
          "Normal erase preview must show surviving ground + erase tint");

  provider->updateModifiers(Modifiers::Ctrl);
  provider->prepare();
  const auto ctrlTiles = provider->getTiles();
  require(ctrlTiles.size() == 1 && ctrlTiles[0].items.empty() &&
              ctrlTiles[0].zone_color != 0 && ctrlTiles[0].zone_color != normalTiles[0].zone_color,
          "Ctrl super-undraw preview must show removed ground + distinct super-erase tint");
  std::cout << "[PASS] EraserBrush needBorders() & live Autoborder preview\n";
}

void testWaypointBrushGuardsUndoAndHotkeys(const TestItems &fx) {
  TestEnv env;
  auto *wb = env.bc.getWaypointBrush();
  const Position p1{10, 10, 7}, p2{11, 10, 7}, pVoid{15, 15, 7};
  addGroundTile(env.map, fx, p1);
  addGroundTile(env.map, fx, p2);

  wb->setWaypointName("");
  require(!wb->canDraw(env.map, p1), "WaypointBrush must reject empty name");
  wb->setWaypointName("Alpha");
  require(!wb->canDraw(env.map, pVoid) && !wb->canDraw(env.map, {0, 10, 7}) &&
              !wb->canDraw(env.map, {10, 0, 7}) && !wb->canDraw(env.map, {10, 10, 16}) &&
              !wb->canDraw(env.map, {65, 10, 7}),
          "WaypointBrush must reject void, zero XY, invalid floor, and OOB");
  require(wb->canDraw(env.map, p1), "WaypointBrush must accept existing valid tile");

  Services::Preview::BrushPreviewFactory factory;
  auto provider = factory.createProvider(wb, &env.settings, &env.map, &env.reg, nullptr);
  require(provider != nullptr, "Waypoint preview provider missing");
  provider->updateCursorPosition(pVoid);
  provider->prepare();
  require(provider->getTiles().size() == 1 && provider->getTiles()[0].is_invalid,
          "Waypoint preview must set is_invalid over void");
  provider->updateCursorPosition(p1);
  provider->prepare();
  require(provider->getTiles().size() == 1 && !provider->getTiles()[0].is_invalid &&
              provider->getTiles()[0].indicator_type == Core::TileIndicatorType::Waypoint,
          "Waypoint preview must be valid over existing tile");

  ::TestHarness::setTestBrush(env.bc, env.bc.getWaypointBrush());
  require(env.bc.applyBrush(p1), "Place Alpha failed");
  wb->setWaypointName("Beta");
  require(env.bc.applyBrush(p2), "Place Beta failed");
  wb->setWaypointName("Alpha");
  require(env.bc.applyBrush(p2), "Overwrite Beta with Alpha failed");
  require(!env.map.getWaypointByName("Beta") && env.map.getWaypointAt(p2)->name == "Alpha",
          "Overwrite did not replace destination waypoint");
  require(!env.hist.undo(&env.map, &fx.store).empty(), "Undo overwrite failed");
  require(env.map.getWaypointByName("Alpha")->position == p1 &&
              env.map.getWaypointByName("Beta")->position == p2,
          "Undo overwrite must restore both waypoints");
  require(!env.hist.redo(&env.map, &fx.store).empty() &&
              !env.map.getWaypointByName("Beta") && env.map.getWaypointAt(p2)->name == "Alpha",
          "Redo overwrite failed");

  require(env.bc.eraseBrush(p2) && !env.map.getWaypointAt(p2), "Waypoint undraw failed");
  require(!env.hist.undo(&env.map, &fx.store).empty() && env.map.getWaypointAt(p2),
          "Undo waypoint undraw failed");

  const Position pOrphan{22, 22, 7};
  require(env.map.upsertWaypoint("GhostWP", pOrphan), "Orphan waypoint setup failed");
  env.bc.beginStroke(0, true);
  env.bc.continueStroke(pOrphan);
  require(env.bc.endStroke(), "Void orphan waypoint undraw failed");
  require(!env.map.getWaypointAt(pOrphan) && !env.map.getTile(pOrphan),
          "Void orphan undraw must remove waypoint without creating tile");
  require(!env.hist.undo(&env.map, &fx.store).empty() && env.map.getWaypointAt(pOrphan),
          "Undo void orphan waypoint undraw failed");

  const auto hotkeys = Services::HotkeyRegistry::createDefaults();
  const auto *binding = hotkeys.findByAction(Actions::SHOW_WAYPOINTS);
  require(binding && Services::HotkeyRegistry::formatShortcut(*binding) == "Shift+W",
          "SHOW_WAYPOINTS default hotkey must be Shift+W");
  std::cout << "[PASS] WaypointBrush guards, overwrite/void undo & SHOW_WAYPOINTS\n";
}

void testTownTempleBrushGuardsCancelPreviewAndNoOp(const TestItems &fx) {
  TestEnv env;
  const Position pTemple{10, 10, 7}, pOther{12, 10, 7}, pNoGround{14, 10, 7}, pVoid{16, 10, 7};
  addGroundTile(env.map, fx, pTemple);
  addGroundTile(env.map, fx, pOther);
  addTypedItem(*env.map.getOrCreateTile(pNoGround), 200, fx.plain);

  env.map.addTown(1, "Thais", pTemple);
  auto *tb = env.bc.getTownTempleBrush();
  tb->setTownId(1, "Thais");

  require(!tb->canDraw(env.map, pVoid) && !tb->canDraw(env.map, pNoGround) &&
              !tb->canDraw(env.map, {0, 10, 7}) && !tb->canDraw(env.map, {10, 0, 7}) &&
              !tb->canDraw(env.map, {10, 10, 16}) && !tb->canDraw(env.map, {65, 10, 7}),
          "TownTempleBrush must reject void, non-ground, zero XY, invalid floor, and OOB");
  require(tb->canDraw(env.map, pTemple) && tb->canDraw(env.map, pOther),
          "TownTempleBrush must accept valid ground tiles");

  Services::Preview::BrushPreviewFactory factory;
  auto provider = factory.createProvider(tb, &env.settings, &env.map, &env.reg, nullptr);
  require(provider != nullptr, "TownTemple preview provider missing");
  provider->updateCursorPosition(pNoGround);
  provider->prepare();
  require(provider->getTiles().size() == 1 && provider->getTiles()[0].is_invalid,
          "TownTemple preview must set is_invalid on non-ground");
  provider->updateCursorPosition(pOther);
  provider->prepare();
  require(provider->getTiles().size() == 1 && !provider->getTiles()[0].is_invalid &&
              provider->getTiles()[0].indicator_type == Core::TileIndicatorType::TownTemple,
          "TownTemple preview must be valid on ground");

  ::TestHarness::setTestBrush(env.bc, env.bc.getPZBrush());
  bool cancelled = false;
  tb->beginPickMode([](const Position &) {}, [&]() { cancelled = true; });
  ::TestHarness::setTestBrush(env.bc, env.bc.getTownTempleBrush());
  AppLogic::CanvasModeCoordinator mode(env.bc);
  require(mode.cancelTownTempleMode(), "cancelTownTempleMode must return true");
  require(cancelled && env.bc.isCurrentBrush(env.bc.getPZBrush()),
          "cancelTownTempleMode must invoke cancel callback and restore previous brush");
  require(!mode.cancelTownTempleMode(), "cancelTownTempleMode must return false when inactive");

  tb->setTownId(1, "Thais");
  ::TestHarness::setTestBrush(env.bc, env.bc.getTownTempleBrush());
  const uint32_t revBefore = env.map.getRevision();
  require(env.bc.applyBrush(pTemple), "Same-pos TownTemple click should succeed");
  require(env.map.getRevision() == revBefore, "Same-pos TownTemple click must not bump revision");
  require(env.bc.isCurrentBrush(env.bc.getPZBrush()),
          "Same-pos TownTemple click must still restore previous brush");
  std::cout << "[PASS] TownTempleBrush guards, cancel, preview & no-op\n";
}

} // namespace

TME_TEST_MAIN(TechnicalEraserNavTests) {
  try {
    TestItems fx;
    testUndoRedoAndItemSpecialAttributes(fx);
    testEraserLeaveUniqueFalse(fx);
    testEraserAutoBorderFalseVoidAndPrune(fx);
    testMetadataTilePreservationAndOtbmRoundTrip(fx);
    testEraserNeedBordersAndLivePreview(fx);
    testWaypointBrushGuardsUndoAndHotkeys(fx);
    testTownTempleBrushGuardsCancelPreviewAndNoOp(fx);
    std::cout << "TechnicalEraserNavTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TechnicalEraserNavTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
