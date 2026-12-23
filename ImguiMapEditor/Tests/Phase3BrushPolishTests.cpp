#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushDragShapes.h"
#include "Brushes/BrushFloorBelowOps.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Controllers/MapInputController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "IO/HotkeyTomlReader.h"
#include "Services/BookmarkSlotService.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Utils/BrushPreviewResolver.h"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;
using namespace MapEditor;

namespace {

void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

void testSizeHotkeysAndToml(const fs::path &dataRoot) {
  auto defaults = Services::HotkeyRegistry::createDefaults();
  for (const auto *action : {Domain::Actions::BRUSH_SIZE_INC,
                             Domain::Actions::BRUSH_SIZE_DEC,
                             Domain::Actions::BRUSH_SIZE_INC_ALT,
                             Domain::Actions::BRUSH_SIZE_DEC_ALT}) {
    require(defaults.findByAction(action) != nullptr,
            std::string("Missing default hotkey binding: ") + action);
  }
  require(defaults.findByKey(GLFW_KEY_RIGHT_BRACKET, 0)->action_id ==
              Domain::Actions::BRUSH_SIZE_INC,
          "']' must bind BRUSH_SIZE_INC");
  require(defaults.findByKey(GLFW_KEY_LEFT_BRACKET, 0)->action_id ==
              Domain::Actions::BRUSH_SIZE_DEC,
          "'[' must bind BRUSH_SIZE_DEC");
  require(defaults.findByKey(GLFW_KEY_EQUAL, 0)->action_id ==
              Domain::Actions::BRUSH_SIZE_INC_ALT,
          "'+'/'=' must bind BRUSH_SIZE_INC_ALT");
  require(defaults.findByKey(GLFW_KEY_MINUS, 0)->action_id ==
              Domain::Actions::BRUSH_SIZE_DEC_ALT,
          "'-' must bind BRUSH_SIZE_DEC_ALT");
  require(defaults.findByKey(GLFW_KEY_EQUAL, GLFW_MOD_CONTROL)->action_id ==
              Domain::Actions::ZOOM_IN,
          "Ctrl+= must remain ZOOM_IN");
  require(defaults.findByKey(GLFW_KEY_MINUS, GLFW_MOD_CONTROL)->action_id ==
              Domain::Actions::ZOOM_OUT,
          "Ctrl+- must remain ZOOM_OUT");

  Domain::HotkeyBindingMap loadedBindings;
  require(IO::HotkeyTomlReader::load(dataRoot / "hotkeys.toml", loadedBindings),
          "hotkeys.toml load failed");
  Services::HotkeyRegistry loaded;
  for (const auto &[_, binding] : loadedBindings) {
    loaded.registerBinding(binding);
  }
  require(loaded.findByAction(Domain::Actions::BRUSH_SIZE_INC) != nullptr &&
              loaded.findByAction(Domain::Actions::BRUSH_SIZE_DEC) != nullptr &&
              loaded.findByAction(Domain::Actions::BRUSH_SIZE_INC_ALT) != nullptr &&
              loaded.findByAction(Domain::Actions::BRUSH_SIZE_DEC_ALT) != nullptr,
          "hotkeys.toml missing brush size bindings");

  Services::BrushSettingsService settings;
  settings.setExactBrushSize(false);
  settings.setStandardSize(0);
  Brushes::BrushController ctrl;
  ctrl.setBrushSettingsService(&settings);
  const std::vector<int> expected{0, 1, 2, 4, 6, 8, 11};
  for (size_t i = 1; i < expected.size(); ++i) {
    ctrl.stepBrushSize(1);
    require(settings.getStandardSize() == expected[i],
            "stepBrushSize(+1) did not follow LEGACY_SIZE_PROGRESSION");
  }
  for (size_t i = expected.size() - 1; i > 0; --i) {
    ctrl.stepBrushSize(-1);
    require(settings.getStandardSize() == expected[i - 1],
            "stepBrushSize(-1) did not step back along LEGACY_SIZE_PROGRESSION");
  }
  settings.setExactBrushSize(true);
  settings.setBrushSizeAxes(1, 1);
  ctrl.stepBrushSize(1);
  require(settings.getBrushSizeX() == 2 && settings.getBrushSizeY() == 2,
          "Exact-mode stepBrushSize(+1) must increment by 1");
  ctrl.stepBrushSize(-1);
  require(settings.getBrushSizeX() == 1 && settings.getBrushSizeY() == 1,
          "Exact-mode stepBrushSize(-1) must decrement by 1");
  settings.setDefaultSpawnRadius(3);
  ctrl.activateSpawnBrush();
  ctrl.stepBrushSize(1);
  require(settings.getDefaultSpawnRadius() == 4,
          "SpawnBrush stepBrushSize(+1) must increment spawn radius");
  std::cout << "[PASS] Size hotkeys & legacy/exact/spawn stepping\n";
}

void testBookmarkSlotsPersistence() {
  const fs::path tempCfg =
      fs::temp_directory_path() / "tme_phase3_bookmark_test.toml";
  std::error_code ec;
  fs::remove(tempCfg, ec);
  {
    Services::ConfigService cfg;
    cfg.setConfigPath(tempCfg);
    Services::BookmarkSlotService slots;
    slots.setBrush(0, "grass");
    slots.setRawItem(1, 2148);
    slots.setPosition(2, Domain::Position{100, 200, 7});
    slots.clear(3);
    slots.saveToConfig(cfg);

    Services::BookmarkSlotService reloaded;
    reloaded.loadFromConfig(cfg);
    require(reloaded.get(0).kind == Services::BookmarkSlot::Kind::Brush && reloaded.get(0).brush_name == "grass", "slot 0");
    require(reloaded.get(1).kind == Services::BookmarkSlot::Kind::RawItem && reloaded.get(1).raw_item_id == 2148, "slot 1");
    require(reloaded.get(2).kind == Services::BookmarkSlot::Kind::Position && reloaded.get(2).position == Domain::Position(100, 200, 7), "slot 2");
    require(reloaded.get(3).kind == Services::BookmarkSlot::Kind::None, "slot 3");
  }
  fs::remove(tempCfg, ec);
  std::cout << "[PASS] BookmarkSlotService round-trip\n";
}

void testBrushDisplayIdentity() {
  Services::ClientDataService cd;
  Domain::ItemType uniqueA;
  uniqueA.server_id = 500;
  uniqueA.client_id = 9001;
  uniqueA.group = Domain::ItemGroup::Ground;
  uniqueA.flags = Domain::ItemFlag::None;

  Domain::ItemType dup1 = uniqueA;
  dup1.server_id = 600;
  dup1.client_id = 9002;
  Domain::ItemType dup2 = dup1;
  dup2.server_id = 601;

  Domain::ItemType ambig1 = uniqueA;
  ambig1.server_id = 700;
  ambig1.client_id = 9003;
  Domain::ItemType ambig2 = ambig1;
  ambig2.server_id = 701;
  ambig2.flags = Domain::ItemFlag::Unpassable;

  cd.getMutableItemDefinitionStore().setItems(
      {uniqueA, dup1, dup2, ambig1, ambig2});

  const auto matches = cd.getItemDefinitionStore().findAllByClientId(9002);
  require(matches.size() == 2 && matches[0] == 600 && matches[1] == 601,
          "findAllByClientId must return all matching server IDs");

  Brushes::BrushRegistry reg;
  auto bUnique = std::make_unique<Brushes::GroundBrush>("u", 0, reg);
  bUnique->setPreviewDescriptor(Brushes::BrushPreviewDescriptor::clientItem(9001));
  auto *bUniquePtr = bUnique.get();
  reg.addBrush(std::move(bUnique));

  auto bDup = std::make_unique<Brushes::GroundBrush>("d", 0, reg);
  bDup->setPreviewDescriptor(Brushes::BrushPreviewDescriptor::clientItem(9002));
  auto *bDupPtr = bDup.get();
  reg.addBrush(std::move(bDup));

  auto bAmbig = std::make_unique<Brushes::GroundBrush>("a", 0, reg);
  bAmbig->setPreviewDescriptor(Brushes::BrushPreviewDescriptor::clientItem(9003));
  auto *bAmbigPtr = bAmbig.get();
  reg.addBrush(std::move(bAmbig));

  require(UI::Utils::ResolveBrushDisplayServerId(bUniquePtr, &cd) == 500u,
          "Unique client_id must resolve server_id 500");
  require(UI::Utils::ResolveBrushDisplayServerId(bDupPtr, &cd) == 600u,
          "Identical-flag duplicate client_id must resolve first server_id");
  require(!UI::Utils::ResolveBrushDisplayServerId(bAmbigPtr, &cd).has_value(),
          "Ambiguous client_id with differing flags must NOT resolve server_id");

  const auto metaUnique = UI::resolveBrushDisplayMeta(bUniquePtr, &reg, &cd);
  require(metaUnique.clientId == 9001 && metaUnique.serverId == 500,
          "PaletteGridFilter must resolve client_id + unambiguous server_id");
  const auto metaAmbig = UI::resolveBrushDisplayMeta(bAmbigPtr, &reg, &cd);
  require(metaAmbig.clientId == 9003 && metaAmbig.serverId == 0,
          "PaletteGridFilter must leave ambiguous client_id serverId unset");

  // Placeholder name collision must never overwrite a real brush's BrushId
  const auto realId = reg.getBrushId(bUniquePtr);
  auto *placeholder = reg.getOrCreatePlaceholderBrush("u");
  require(placeholder != nullptr && placeholder->getType() == Brushes::BrushType::Placeholder,
          "getOrCreatePlaceholderBrush must return a PlaceholderBrush");
  const auto phId = reg.getBrushId(placeholder);
  require(phId != Brushes::InvalidBrushId && phId != realId &&
              reg.getBrushById(realId) == bUniquePtr &&
              reg.getBrushById(phId) == placeholder &&
              reg.getBrush("u") == bUniquePtr,
          "Placeholder collision must preserve real brush ID and lookup");
  std::cout << "[PASS] BrushDisplayIdentity separation & placeholder collision\n";
}

void testClickFallthroughRegression() {
  Domain::SelectionSettings selSettings;
  AppLogic::MapInputController input(selSettings, nullptr);
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->setSize(64, 64);
  const Domain::Position pos{10, 10, 7};
  map->getOrCreateTile(pos)->addItem(std::make_unique<Domain::Item>(2148));
  auto doc = std::make_unique<Domain::MapInstance>(std::move(map));
  AppLogic::EditorSession session(std::move(doc), 1, nullptr);

  Brushes::BrushRegistry reg;
  Brushes::BrushController bc;
  bc.initialize(session.getMap(), &session.getHistoryManager(), nullptr);
  bc.setBrushRegistry(&reg);
  // Activate PZBrush on a groundless tile with an item where canDraw rejects
  bc.activatePZBrush();
  Domain::ChunkedMap *m = session.getMap();
  const Domain::Position voidPos{12, 12, 7};
  m->getOrCreateTile(voidPos)->addItem(std::make_unique<Domain::Item>(2148));
  input.setBrushController(&bc);
  input.onLeftClick(voidPos, 0, {0.0f, 0.0f}, &session, 1.0f, 0);
  require(session.getSelectionService().isEmpty(),
          "Rejected brush click must NOT fall through to item selection");
  std::cout << "[PASS] Brush click fallthrough regression\n";
}

void testGeometricDragShapesAndUndo() {
  Brushes::BrushRegistry reg;
  auto gb = std::make_unique<Brushes::GroundBrush>("grass", 4526, reg);
  gb->addGroundItem(4526, 10);
  auto *gbPtr = gb.get();
  reg.addBrush(std::move(gb));

  auto wb = std::make_unique<Brushes::WallBrush>("stone wall", 1050, reg);
  wb->addWallItem(Brushes::WallAlign::Horizontal, 1050, 10);
  wb->addWallItem(Brushes::WallAlign::Vertical, 1051, 10);
  wb->addWallItem(Brushes::WallAlign::Corner, 1052, 10);
  wb->addWallItem(Brushes::WallAlign::Pole, 1053, 10);
  auto *wbPtr = wb.get();
  reg.addBrush(std::move(wb));

  const auto wallTiles = Brushes::computeGeometricDragTiles(
      *wbPtr, Services::BrushShape::Square, {10, 10, 7}, {13, 13, 7});
  require(wallTiles.drawTiles.size() == 12,
          "4x4 hollow wall box must have 12 perimeter tiles");
  require(std::find(wallTiles.drawTiles.begin(), wallTiles.drawTiles.end(),
                    Domain::Position(11, 11, 7)) == wallTiles.drawTiles.end(),
          "Hollow wall box must exclude interior tiles");

  const auto sqTiles = Brushes::computeGeometricDragTiles(
      *gbPtr, Services::BrushShape::Square, {13, 12, 7}, {11, 10, 7});
  require(sqTiles.drawTiles.size() == 9,
          "Inverted 3x3 square drag must fill 9 tiles");

  const auto circTiles = Brushes::computeGeometricDragTiles(
      *gbPtr, Services::BrushShape::Circle, {10, 10, 7}, {6, 8, 7});
  // width = 4, startX=6,endX=10,startY=6,endY=10, center=(8,8), radii=2.005
  // integer points with hypot < 2.005: 13 tiles
  require(circTiles.drawTiles.size() == 13,
          "Redux Circle drag (width=4, negative anchor) expected 13 tiles, got " +
              std::to_string(circTiles.drawTiles.size()));

  Domain::ChunkedMap map;
  map.setSize(64, 64);
  Domain::History::HistoryManager history;
  Services::BrushSettingsService settings;
  settings.setBrushShape(Services::BrushShape::Square);
  settings.setAutoBorder(false);
  Services::Preview::PreviewService preview;
  Brushes::BrushController bc;
  bc.initialize(&map, &history, nullptr);
  bc.setBrushRegistry(&reg);
  bc.setBrushSettingsService(&settings);
  bc.setPreviewService(&preview);
  bc.setBrush(gbPtr);
  preview.setProvider(std::make_unique<Services::Preview::AutoborderBrushPreviewProvider>(
      gbPtr, &settings, &map, &reg, nullptr));

  bc.beginStroke(Brushes::Modifiers::Shift, false);
  bc.continueStroke({10, 10, 7});
  bc.continueStroke({12, 12, 7});
  require(preview.getPreviewTiles().size() == 9,
          "Live Shift-drag preview must show 9 square tiles");
  bc.endStroke(Brushes::Modifiers::Shift, false);
  for (int y = 10; y <= 12; ++y) {
    for (int x = 10; x <= 12; ++x) {
      const auto *t = map.getTile(x, y, 7);
      require(t && t->getGround() && t->getGround()->getServerId() == 4526,
              "Shift-drag Square commit missing ground tile");
    }
  }
  require(!history.undo(&map, nullptr).empty(), "Single Undo of Shift-drag failed");
  require(map.getTile(11, 11, 7) == nullptr || !map.getTile(11, 11, 7)->hasGround(),
          "Undo must revert entire Shift-drag square in one step");

  // Ctrl+Shift-drag erase
  bc.beginStroke(Brushes::Modifiers::Shift, false);
  bc.continueStroke({10, 10, 7});
  bc.continueStroke({11, 11, 7});
  bc.endStroke(Brushes::Modifiers::Shift, false);
  bc.beginStroke(Brushes::Modifiers::Shift, true);
  bc.continueStroke({10, 10, 7});
  bc.continueStroke({11, 11, 7});
  bc.endStroke(Brushes::Modifiers::Shift, true);
  require(!map.getTile(10, 10, 7) || !map.getTile(10, 10, 7)->hasGround(),
          "Ctrl+Shift-drag erase must clear ground tiles");

  // Escape / focus-loss cancel must abort deferred Shift-drag without committing
  bc.beginStroke(Brushes::Modifiers::Shift, false);
  bc.continueStroke({20, 20, 7});
  bc.continueStroke({22, 22, 7});
  require(preview.getPreviewTiles().size() == 9,
          "Deferred Shift-drag preview before cancel must show 9 tiles");
  bc.cancelStroke();
  require(!map.getTile(20, 20, 7) || !map.getTile(20, 20, 7)->hasGround(),
          "cancelStroke() must abort deferred Shift-drag without committing");
  require(preview.getPreviewTiles().size() != 9,
          "cancelStroke() must clear custom footprint override on preview");

  // WallBrush Shift-drag commits 12-tile hollow box and reverts in 1 Undo
  bc.setBrush(wbPtr);
  bc.beginStroke(Brushes::Modifiers::Shift, false);
  bc.continueStroke({30, 30, 7});
  bc.continueStroke({33, 33, 7});
  bc.endStroke(Brushes::Modifiers::Shift, false);
  require(map.getTile(30, 30, 7) && map.getTile(30, 30, 7)->getItemCount() > 0 &&
              (!map.getTile(31, 31, 7) || map.getTile(31, 31, 7)->getItemCount() == 0),
          "WallBrush Shift-drag must place hollow perimeter walls");
  require(!history.undo(&map, nullptr).empty() &&
              (!map.getTile(30, 30, 7) || map.getTile(30, 30, 7)->getItemCount() == 0),
          "Single Undo must revert WallBrush Shift-drag");

  // Alt+Shift drag locks altReplaceState_ onto geometricDragStart_, not top-left corner
  bc.setBrush(gbPtr);
  map.getOrCreateTile({42, 42, 7})->setGround(std::make_unique<Domain::Item>(103));
  map.getOrCreateTile({43, 43, 7})->setGround(std::make_unique<Domain::Item>(999));
  bc.beginStroke(Brushes::Modifiers::Shift | Brushes::Modifiers::Alt, false);
  bc.continueStroke({43, 43, 7}); // start has 999 (top-left 42,42 has 103)
  bc.continueStroke({42, 42, 7});
  bc.endStroke(Brushes::Modifiers::Shift | Brushes::Modifiers::Alt, false);
  require(map.getTile(42, 42, 7)->getGround()->getServerId() == 103 &&
              map.getTile(43, 43, 7)->getGround()->getServerId() == 4526,
          "Alt+Shift drag must lock replace target to start tile, not top-left");
  std::cout << "[PASS] Shift-drag geometric shapes, cancel, Wall & Alt+Shift\n";
}

void testDrawOnFloorBelow() {
  Services::BrushSettingsService defaultSettings;
  require(defaultSettings.getFloorBelowOffsetX() == -1 &&
              defaultSettings.getFloorBelowOffsetY() == -1,
          "Default floor-below offset must match Redux (-1, -1)");
  const fs::path tempCfg =
      fs::temp_directory_path() / "tme_phase3_floor_below_test.toml";
  std::error_code ec;
  fs::remove(tempCfg, ec);
  Services::BrushSettingsService settings;
  {
    Services::ConfigService cfg;
    cfg.setConfigPath(tempCfg);
    settings.setDrawOnFloorBelow(true);
    settings.setFloorBelowOffsetX(1);
    settings.setFloorBelowOffsetY(-1);
    settings.saveToConfig(cfg);
    Services::BrushSettingsService loaded;
    loaded.loadFromConfig(cfg);
    require(loaded.isDrawOnFloorBelow() && loaded.getFloorBelowOffsetX() == 1 &&
                loaded.getFloorBelowOffsetY() == -1,
            "Floor-below settings persistence round-trip failed");
  }
  fs::remove(tempCfg, ec);

  Brushes::BrushRegistry reg;
  auto gb = std::make_unique<Brushes::GroundBrush>("dirt", 103, reg);
  gb->addGroundItem(103, 10);
  auto *gbPtr = gb.get();
  reg.addBrush(std::move(gb));

  require(!Brushes::shouldDrawOnFloorBelow(gbPtr, &settings, Brushes::Modifiers::Alt, false),
          "Alt must disable draw-on-floor-below");
  require(!Brushes::shouldDrawOnFloorBelow(gbPtr, &settings, 0, true),
          "Erase mode (Ctrl) must disable draw-on-floor-below");
  require(Brushes::shouldDrawOnFloorBelow(gbPtr, &settings, 0, false),
          "GroundBrush with draw_on_floor_below must enable punch");

  Domain::ChunkedMap map;
  map.setSize(64, 64);
  Domain::History::HistoryManager history;
  map.getOrCreateTile({10, 10, 7})->setGround(std::make_unique<Domain::Item>(103));

  settings.setExactBrushSize(true);
  settings.setBrushSizeAxes(1, 1);
  settings.setAutoBorder(false);

  Brushes::BrushController bc;
  bc.initialize(&map, &history, nullptr);
  bc.setBrushRegistry(&reg);
  bc.setBrushSettingsService(&settings);
  bc.setBrush(gbPtr);

  require(bc.applyBrush({10, 10, 7}, 0), "Floor-below applyBrush failed");
  require(!map.getTile(10, 10, 7) || !map.getTile(10, 10, 7)->hasGround(),
          "Floor-below punch must erase ground on floor z");
  const auto *below = map.getTile(11, 9, 8);
  require(below && below->getGround() && below->getGround()->getServerId() == 103,
          "Floor-below punch must place ground on (x+ox, y+oy, z+1)");

  require(!history.undo(&map, nullptr).empty(), "Floor-below single undo failed");
  require(map.getTile(10, 10, 7) && map.getTile(10, 10, 7)->hasGround(),
          "Undo must restore ground on floor z");
  require(!map.getTile(11, 9, 8) || !map.getTile(11, 9, 8)->hasGround(),
          "Undo must revert ground on floor z+1");

  require(!history.redo(&map, nullptr).empty(), "Floor-below redo failed");
  require((!map.getTile(10, 10, 7) || !map.getTile(10, 10, 7)->hasGround()) &&
              map.getTile(11, 9, 8) && map.getTile(11, 9, 8)->hasGround(),
          "Redo must reapply punch on both floors");

  // Shift-drag suppressed while draw_on_floor_below is active (punches immediately)
  map.getOrCreateTile({15, 15, 7})->setGround(std::make_unique<Domain::Item>(103));
  bc.beginStroke(Brushes::Modifiers::Shift, false);
  bc.continueStroke({15, 15, 7});
  require((!map.getTile(15, 15, 7) || !map.getTile(15, 15, 7)->hasGround()) &&
              map.getTile(16, 14, 8) && map.getTile(16, 14, 8)->hasGround(),
          "draw_on_floor_below must suppress Shift-drag deferral");
  bc.endStroke(Brushes::Modifiers::Shift, false);
  auto *pzTile = map.getOrCreateTile({18, 18, 7});
  pzTile->setGround(std::make_unique<Domain::Item>(103));
  pzTile->addFlag(Domain::TileFlag::ProtectionZone);
  require(bc.applyBrush({18, 18, 7}, 0), "Floor-below PZ punch failed");
  require(map.getTile(18, 18, 7) == nullptr, "PZ cleared and empty punched tile pruned");
  require(!history.undo(&map, nullptr).empty() &&
              map.getTile(18, 18, 7) &&
              map.getTile(18, 18, 7)->hasFlag(Domain::TileFlag::ProtectionZone),
          "PZ restored on undo");
  // autoBorder == true re-borderizes outer border rule on floor below
  Brushes::BorderBlock outerBlock;
  outerBlock.addItem(Brushes::EdgeType::N, 8801, 10);
  gbPtr->addBorderRule({.block = outerBlock, .outer = true, .targetNone = true});
  map.getOrCreateTile({25, 25, 7})->setGround(std::make_unique<Domain::Item>(103));
  settings.setAutoBorder(true);
  require(bc.applyBrush({25, 25, 7}, 0), "Auto-border floor-below failed");
  const auto *southBelow = map.getTile(26, 25, 8);
  require(southBelow && southBelow->getItemCount() > 0,
          "Auto-border floor-below must place outer border on z+1 neighbor");

  // z == 15 safe no-op
  map.getOrCreateTile({10, 10, 15})->setGround(std::make_unique<Domain::Item>(103));
  std::vector<Domain::Position> mutated;
  history.beginOperation("Noop z15", Domain::History::ActionType::Draw, nullptr);
  const bool z15Applied = Brushes::applyGroundFloorBelow(
      map, history, &reg, *gbPtr, {{10, 10, 15}}, {}, 0, 0, false, mutated);
  history.cancelOperation();
  require(!z15Applied && map.getTile(10, 10, 15)->hasGround(),
          "Floor-below on z == 15 must be a safe no-op");
  std::cout << "[PASS] Draw on floor below, offset, undo/redo & z=15 safety\n";
}

} // namespace

int main() {
  try {
    const fs::path dataRoot = fs::path(PHASE3_TESTS_SOURCE_DIR).parent_path() / "data";
    testSizeHotkeysAndToml(dataRoot);
    testBookmarkSlotsPersistence();
    testBrushDisplayIdentity();
    testClickFallthroughRegression();
    testGeometricDragShapesAndUndo();
    testDrawOnFloorBelow();
    std::cout << "Phase3BrushPolishTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "Phase3BrushPolishTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
