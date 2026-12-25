#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FluidColorMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Domain/HotkeyDefinitions.h"
#include "IO/HotkeyTomlReader.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/DoodadBrushPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "Tests/BrushCoreOwnershipTests.h"
#include "Tests/TestTempDir.h"
#include "UI/Helpers/BrushToolOptionsModel.h"

namespace fs = std::filesystem;

namespace {

using MapEditor::Brushes::BrushController;
using MapEditor::Brushes::BrushRegistry;
using MapEditor::Brushes::BrushType;
using MapEditor::Brushes::DoodadAlternative;
using MapEditor::Brushes::DoodadBrush;
using MapEditor::Brushes::DrawContext;
using MapEditor::Brushes::IBrush;
using MapEditor::Brushes::WallDecorationBrush;
using MapEditor::Domain::ChunkedMap;
using MapEditor::Domain::HotkeyBinding;
using MapEditor::Domain::HotkeyBindingMap;
using MapEditor::Domain::Position;
using MapEditor::Domain::History::HistoryManager;
using MapEditor::Services::BrushSettingsService;
using MapEditor::Services::BrushShape;
using MapEditor::Services::ConfigService;
using MapEditor::Services::HotkeyRegistry;
using MapEditor::Services::Preview::BrushPreviewFactory;
using MapEditor::Services::Preview::DoodadBrushPreviewProvider;
using MapEditor::Services::Preview::PreviewService;

void require(bool condition, const std::string &msg) {
  if (!condition) {
    throw std::runtime_error(msg);
  }
}

class DummyBrush final : public IBrush {
public:
  DummyBrush(std::string name, BrushType type, bool needBorders = false,
             size_t maxVar = 1)
      : name_(std::move(name)), type_(type), needBorders_(needBorders),
        maxVar_(maxVar) {}

  const std::string &getName() const override { return name_; }
  BrushType getType() const override { return type_; }
  uint32_t getLookId() const override { return 0; }
  bool needBorders() const override { return needBorders_; }
  size_t getMaxVariation() const override { return maxVar_; }
  [[nodiscard]] size_t getVariation() const override { return variation_; }
  void setVariation(size_t index) override { variation_ = index; }

  bool draw(ChunkedMap &, MapEditor::Domain::Tile *,
            const DrawContext &) override {
    return false;
  }
  bool undraw(ChunkedMap &, MapEditor::Domain::Tile *) override {
    return false;
  }

private:
  std::string name_;
  BrushType type_;
  bool needBorders_;
  size_t maxVar_;
  size_t variation_ = 0;
};

void assertNoExactDuplicates(const HotkeyRegistry &registry,
                             const std::string &label) {
  std::set<std::pair<int32_t, int32_t>> seen;
  for (const auto &[id, binding] : registry.getAllBindings()) {
    const auto inserted = seen.insert({binding.key, binding.mods}).second;
    require(inserted, label + ": duplicate (key, mods) for action " + id);
  }
}

void testBrushSettingsServiceSizeAndFootprints() {
  BrushSettingsService service;

  service.setExactBrushSize(true);
  require(service.isExactBrushSize(), "Exact size mode should be active");
  service.setBrushSizeAxes(3, 4);
  require(service.getBrushSizeX() == 3, "Size X should be 3");
  require(service.getBrushSizeY() == 4, "Size Y should be 4");
  require(service.getEffectiveAxisSpanX() == 3, "Exact X span should be 3");
  require(service.getEffectiveAxisSpanY() == 4, "Exact Y span should be 4");

  service.setExactBrushSize(false);
  require(!service.isExactBrushSize(), "Radius size mode should be active");
  service.setBrushSizeAxes(2, 3);
  require(service.getEffectiveAxisSpanX() == 5, "Radius X span should be 5");
  require(service.getEffectiveAxisSpanY() == 7, "Radius Y span should be 7");

  service.setBrushAspectRatioLocked(true);
  service.setBrushSizeX(5);
  require(service.getBrushSizeY() == 5, "Aspect lock should sync Y with X");
  service.setBrushSizeY(8);
  require(service.getBrushSizeX() == 8, "Aspect lock should sync X with Y");

  service.setExactBrushSize(false);
  service.setBrushShape(BrushShape::Square);
  service.setBrushSizeAxes(1, 1);
  require(service.getBrushOffsets().size() == 9, "Square r=1 should be 9");

  service.setBrushShape(BrushShape::Circle);
  require(service.getBrushOffsets().size() == 5, "Circle r=1 should be 5");

  service.setStandardSize(2);
  service.increaseSize();
  require(service.getStandardSize() == 4, "Legacy step 2 -> 4");
  service.increaseSize();
  require(service.getStandardSize() == 6, "Legacy step 4 -> 6");
  service.decreaseSize();
  require(service.getStandardSize() == 4, "Legacy step 6 -> 4");

  service.setBrushShape(BrushShape::Circle);
  service.setBrushSizeAxes(1, 1);
  require(service.getBrushOffsets(true).size() == 9,
          "Spawn forceSquare should be 9");
}

void testVisibilityHelpers() {
  DummyBrush ground("Ground", BrushType::Ground, true);
  DummyBrush waypoint("Waypoint", BrushType::Waypoint);
  DummyBrush door("Door", BrushType::Door);
  DummyBrush doodad("Doodad", BrushType::Doodad);
  DummyBrush spawn("Spawn", BrushType::Spawn);

  require(!MapEditor::UI::BrushToolOptionsModel::hasBrushSizeControls(&waypoint),
          "Waypoint should hide size controls");
  require(MapEditor::UI::BrushToolOptionsModel::hasBrushSizeControls(&ground),
          "Ground should show size controls");
  require(MapEditor::UI::BrushToolOptionsModel::hasThicknessControl(&doodad),
          "Doodad should show thickness");
  require(!MapEditor::UI::BrushToolOptionsModel::hasThicknessControl(&ground),
          "Ground should hide thickness");
  require(
      MapEditor::UI::BrushToolOptionsModel::hasPreviewBorderControl(&ground),
      "Ground should show preview border");
  require(
      !MapEditor::UI::BrushToolOptionsModel::hasPreviewBorderControl(&waypoint),
      "Waypoint should hide preview border");
  require(MapEditor::UI::BrushToolOptionsModel::hasLockDoorsControl(&door),
          "Door should show lock doors");
  require(!MapEditor::UI::BrushToolOptionsModel::hasLockDoorsControl(&ground),
          "Ground should hide lock doors");
  require(MapEditor::UI::BrushToolOptionsModel::isCreatureToolMode(&spawn),
          "Spawn should be creature tool mode");
  require(MapEditor::UI::BrushToolOptionsModel::hasSpawnControls(&spawn),
          "Spawn should show spawn controls");
  require(!MapEditor::UI::BrushToolOptionsModel::isCreatureToolMode(&ground),
          "Ground should not be creature tool mode");
}

void testHotkeysCollisionFreeAndFormatting() {
  const HotkeyRegistry defaults = HotkeyRegistry::createDefaults();
  assertNoExactDuplicates(defaults, "createDefaults");

  for (int slot = 0; slot < 10; ++slot) {
    const auto suffix = std::to_string(slot);
    require(defaults.findByAction("BRUSH_SLOT_" + suffix) == nullptr &&
                defaults.findByAction("BRUSH_STORE_SLOT_" + suffix) == nullptr &&
                defaults.findByKey(GLFW_KEY_0 + slot, 0) == nullptr &&
                defaults.findByKey(GLFW_KEY_0 + slot, GLFW_MOD_CONTROL) == nullptr,
            "All BRUSH_SLOT_0..9 / BRUSH_STORE_SLOT_0..9 must be removed");
  }

  const auto *zoomReset = defaults.findByAction("ZOOM_RESET");
  require(zoomReset && zoomReset->key == GLFW_KEY_0 &&
              zoomReset->mods == (GLFW_MOD_CONTROL | GLFW_MOD_SHIFT),
          "ZOOM_RESET must bind Ctrl+Shift+0");

  const auto *showShade = defaults.findByAction("SHOW_SHADE");
  require(showShade && showShade->key == GLFW_KEY_F9 && showShade->mods == 0,
          "SHOW_SHADE must bind F9");

  require(defaults.findByAction("BRUSH_RESTORE_LAST") == nullptr &&
              defaults.findByKey(GLFW_KEY_Q, 0) == nullptr,
          "BRUSH_RESTORE_LAST (Q) must be removed");

  require(!defaults.hasConflict(GLFW_KEY_Z, GLFW_MOD_CONTROL | GLFW_MOD_ALT),
          "hasConflict must use exact modifier equality");
  require(defaults.hasConflict(GLFW_KEY_Z, GLFW_MOD_CONTROL),
          "hasConflict must detect exact Ctrl+Z match");

  const fs::path hotkeysPath =
      fs::path(BRUSH_CORE_TESTS_SOURCE_DIR).parent_path() / "data" /
      "hotkeys.toml";
  HotkeyBindingMap tomlMap;
  require(MapEditor::IO::HotkeyTomlReader::load(hotkeysPath, tomlMap),
          "Failed to load data/hotkeys.toml");
  HotkeyRegistry tomlRegistry;
  for (const auto &[id, b] : tomlMap) {
    tomlRegistry.registerBinding(b);
  }
  assertNoExactDuplicates(tomlRegistry, "data/hotkeys.toml");
  require(tomlRegistry.findByAction("BRUSH_REFRESH_CURRENT") == nullptr,
          "data/hotkeys.toml must not bind BRUSH_REFRESH_CURRENT");
  require(tomlRegistry.findByAction("BRUSH_RESTORE_LAST") == nullptr,
          "data/hotkeys.toml must not bind retired BRUSH_RESTORE_LAST");
  require(tomlRegistry.findByAction("BRUSH_SLOT_0") == nullptr &&
              tomlRegistry.findByAction("BRUSH_STORE_SLOT_0") == nullptr,
          "data/hotkeys.toml must not bind retired BRUSH_SLOT / BRUSH_STORE_SLOT");

  // Legacy user hotkeys.toml files load as pure TOML via HotkeyTomlReader,
  // and HotkeyRegistry::migrateLegacyBindings() strips retired bindings and
  // migrates SHOW_SHADE Q -> F9 while keeping valid bindings intact.
  {
    TestHarness::ScopedTempDir tmp("tme_brush_core_hotkeys");
    const auto legacyPath = tmp.path / "legacy_hotkeys.toml";
    {
      std::ofstream out(legacyPath);
      out << "version = \"1.0\"\n"
          << "[bindings.brush]\n"
          << "BRUSH_RESTORE_LAST = { key = \"Q\" }\n"
          << "BRUSH_REFRESH_CURRENT = { key = \"R\" }\n"
          << "BRUSH_SLOT_1 = { key = \"1\" }\n"
          << "BRUSH_STORE_SLOT_1 = { key = \"1\", mods = [\"Ctrl\"] }\n"
          << "SELECT_TOOL_TOGGLE = { key = \"Space\" }\n"
          << "[bindings.view]\n"
          << "SHOW_SHADE = { key = \"Q\" }\n";
    }
    HotkeyBindingMap legacyMap;
    require(MapEditor::IO::HotkeyTomlReader::load(legacyPath, legacyMap),
            "Legacy hotkeys.toml with retired bindings must load as raw TOML");
    HotkeyRegistry::migrateLegacyBindings(legacyMap);
    require(!legacyMap.contains("BRUSH_RESTORE_LAST") &&
                !legacyMap.contains("BRUSH_REFRESH_CURRENT") &&
                !legacyMap.contains("BRUSH_SLOT_1") &&
                !legacyMap.contains("BRUSH_STORE_SLOT_1"),
            "HotkeyRegistry::migrateLegacyBindings must strip all retired brush bindings");
    require(legacyMap.contains("SELECT_TOOL_TOGGLE") &&
                legacyMap.contains("SHOW_SHADE") &&
                legacyMap.at("SHOW_SHADE").key == GLFW_KEY_F9 &&
                legacyMap.at("SHOW_SHADE").mods == 0,
            "HotkeyRegistry::migrateLegacyBindings must keep Space and migrate SHOW_SHADE Q -> F9");
  }

  // Primary-modifier isolation in findByKey() & non-"?" formatShortcut() across all defaults.
  {
    const auto *ctrlZ = defaults.findByKey(GLFW_KEY_Z, GLFW_MOD_CONTROL);
    const auto *ctrlShiftZ =
        defaults.findByKey(GLFW_KEY_Z, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT);
    require(ctrlZ && ctrlZ->action_id == "UNDO", "Ctrl+Z must bind UNDO");
    require(!ctrlShiftZ || ctrlShiftZ->action_id != "UNDO",
            "Ctrl+Shift+Z must never match Ctrl+Z (UNDO)");

    const auto *ctrlS = defaults.findByKey(GLFW_KEY_S, GLFW_MOD_CONTROL);
    const auto *ctrlShiftS =
        defaults.findByKey(GLFW_KEY_S, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT);
    require(ctrlS && ctrlS->action_id == "SAVE", "Ctrl+S must bind SAVE");
    require(!ctrlShiftS || ctrlShiftS->action_id != "SAVE",
            "Ctrl+Shift+S must never match Ctrl+S (SAVE)");

    const auto *plainA = defaults.findByKey(GLFW_KEY_A, 0);
    const auto *ctrlA = defaults.findByKey(GLFW_KEY_A, GLFW_MOD_CONTROL);
    require(plainA && (!ctrlA || ctrlA->action_id != plainA->action_id),
            "Ctrl+A must never match plain A binding");

    const auto *plainX = defaults.findByKey(GLFW_KEY_X, 0);
    const auto *shiftX = defaults.findByKey(GLFW_KEY_X, GLFW_MOD_SHIFT);
    require(plainX && (!shiftX || shiftX->action_id != plainX->action_id),
            "Shift+X must never match plain X binding");

    for (const auto &[id, b] : defaults.getAllBindings()) {
      (void)id;
      const std::string formatted = HotkeyRegistry::formatShortcut(b);
      require(!formatted.empty() && formatted.find('?') == std::string::npos,
              "HotkeyRegistry::formatShortcut must never produce '?'");
    }
  }
  require(tomlRegistry.findByAction("ZOOM_RESET") &&
              tomlRegistry.findByAction("ZOOM_RESET")->mods ==
                  (GLFW_MOD_CONTROL | GLFW_MOD_SHIFT),
          "data/hotkeys.toml ZOOM_RESET must be Ctrl+Shift+0");

  require(HotkeyRegistry::formatShortcut(
              HotkeyBinding{"INC", GLFW_KEY_LEFT_BRACKET, 0, "brush"}) == "[",
          "formatShortcut LEFT_BRACKET");
  require(HotkeyRegistry::formatShortcut(
              HotkeyBinding{"DEC", GLFW_KEY_RIGHT_BRACKET, 0, "brush"}) == "]",
          "formatShortcut RIGHT_BRACKET");
  require(HotkeyRegistry::formatShortcut(
              HotkeyBinding{"SPC", GLFW_KEY_SPACE, 0, "brush"}) == "Space",
          "formatShortcut SPACE");
  require(HotkeyRegistry::formatShortcut(
              HotkeyBinding{"F9", GLFW_KEY_F9, 0, "view"}) == "F9",
          "formatShortcut F9");
}

void testListenersReentrancyAndRandomizeDefault() {
  BrushSettingsService service;
  require(!service.getRandomizeDoodads(),
          "randomize_doodads must default to false");

  int c1 = 0;
  int c2 = 0;
  const auto id1 = service.addSettingsChangedListener([&]() { ++c1; });
  service.addSettingsChangedListener([&]() { ++c2; });

  service.setBrushSizeX(3);
  require(c1 == 1 && c2 == 1, "Both listeners must fire");

  service.removeSettingsChangedListener(id1);
  service.setBrushSizeX(4);
  require(c1 == 1 && c2 == 2, "Removed listener must stop firing");

  int selfCount = 0;
  BrushSettingsService::ListenerId selfId = 0;
  selfId = service.addSettingsChangedListener([&]() {
    ++selfCount;
    service.removeSettingsChangedListener(selfId);
  });
  service.setBrushSizeX(5);
  service.setBrushSizeX(6);
  require(selfCount == 1, "Self-removing listener must fire once safely");

  TestHarness::ScopedTempDir cfgTmp("tme_brush_core_cfg");
  const auto tmpCfg = cfgTmp.path / "config.toml";
  service.setRandomizeDoodads(true);
  {
    ConfigService writer;
    writer.setConfigPath(tmpCfg);
    service.saveToConfig(writer);
  }
  BrushSettingsService reloaded;
  {
    ConfigService reader;
    reader.setConfigPath(tmpCfg);
    require(reader.load(), "BrushCoreTests temp config must load from disk");
    reloaded.loadFromConfig(reader);
  }
  require(reloaded.getRandomizeDoodads(),
          "randomize_doodads must round-trip through ConfigService");

  // Destructor unregistration
  int postDestroyCount = 0;
  {
    BrushController tempController;
    PreviewService tempPreview;
    tempController.setBrushSettingsService(&service);
    tempController.setPreviewService(&tempPreview);
    service.addSettingsChangedListener([&]() { ++postDestroyCount; });
  }
  service.setBrushSizeX(7);
  require(postDestroyCount == 1,
          "Destroyed BrushController must not crash settings notification");
}

void testControllerLifecycleVariationSpaceAndSpawnIsolation() {
  BrushRegistry registry;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  HistoryManager history;
  BrushSettingsService settings;
  PreviewService preview;
  BrushPreviewFactory factory;

  BrushController controller;
  controller.initialize(&map, &history, nullptr);
  controller.setBrushRegistry(&registry);
  controller.setBrushSettingsService(&settings);
  controller.setPreviewService(&preview);
  controller.setPreviewFactory(&factory);

  DoodadBrush doodadA("doodad_a", 100, registry, false);
  for (uint16_t id : {100u, 101u, 102u}) {
    DoodadAlternative alt;
    alt.addSingleItem({.itemId = id, .chance = 10});
    doodadA.addAlternative(std::move(alt));
  }
  DummyBrush brushB("brush_b", BrushType::Ground, true, 3);

  ::TestHarness::setTestBrush(controller, &doodadA);
  require(controller.getBrushVariation() == 0 && controller.isPaintMode() &&
              controller.getSelectedBrush() == &doodadA &&
              controller.getActivePaintBrush() == &doodadA,
          "Initial brush activation must enter Paint mode at variation 0");
  controller.setBrushVariation(1);
  require(controller.getBrushVariation() == 1 && controller.isPaintMode(),
          "setBrushVariation updates variation while staying in Paint mode");
  controller.cycleBrushVariation(1);
  require(controller.getBrushVariation() == 2 && controller.isPaintMode(),
          "cycleBrushVariation increments variation while staying in Paint mode");
  controller.setBrushThickness(0.25f);
  require(controller.isPaintMode(),
          "setBrushThickness must preserve Paint mode");

  settings.setUseCustomThickness(false);
  settings.setExactBrushSize(true);
  settings.setBrushSizeAxes(5, 5);
  doodadA.setThickness(0.0f);
  DoodadBrushPreviewProvider doodadPreview(doodadA, &settings, &map);
  const auto tilesBeforeThickness = doodadPreview.getTiles();
  const uint64_t revBeforeThickness = doodadPreview.getContentRevision();
  require(tilesBeforeThickness.size() == 1, "Omitted thickness 0.0f must place 1 tile");
  doodadA.setThickness(0.9f);
  const auto &tilesAfterThickness = doodadPreview.getTiles();
  require(doodadPreview.getContentRevision() > revBeforeThickness &&
              tilesAfterThickness.size() > tilesBeforeThickness.size(),
          "DoodadBrushPreviewProvider must observe thickness updates");
  settings.setStandardSize(0);

  // Switch A -> B -> A preserves A's variation; Space (toggleSelectionTool)
  // toggles between Select mode and the active brush.
  ::TestHarness::setTestBrush(controller, &brushB);
  require(controller.getBrushVariation() == 0 &&
              controller.getCurrentBrush() == &brushB,
          "Brush B starts active at variation 0");
  ::TestHarness::setTestBrush(controller, &doodadA);
  require(controller.getBrushVariation() == 2,
          "Switching back to A must preserve A's variation");

  MapEditor::AppLogic::CanvasModeCoordinator mode(controller);
  ::TestHarness::setTestBrush(controller, &brushB);
  require(mode.toggleSelectionTool() && !controller.hasBrush(),
          "Space should switch from brush to selection mode");
  require(mode.toggleSelectionTool() &&
              controller.getCurrentBrush() == &brushB,
          "Second Space should restore last brush from selection mode");

  // Spawn radius isolation from standard brush size
  settings.setExactBrushSize(false);
  settings.setBrushSizeAxes(4, 4);
  ::TestHarness::setTestBrush(controller, controller.getSpawnBrush());
  settings.setDefaultSpawnRadius(3);
  controller.adjustBrushSize(2);
  require(settings.getDefaultSpawnRadius() == 5,
          "Spawn adjustBrushSize should update spawn radius");
  require(settings.getBrushSizeX() == 4 && settings.getBrushSizeY() == 4 &&
              !settings.isExactBrushSize(),
          "Spawn size adjustment must not overwrite standard brush size");

  // HouseBrush (GroundLike) 3x3 parity
  settings.setExactBrushSize(false);
  settings.setBrushSizeAxes(1, 1);
  settings.setBrushShape(BrushShape::Square);
  controller.getHouseBrush()->setHouseId(1);
  ::TestHarness::setTestBrush(controller, controller.getHouseBrush());
  require(controller.applyBrush(Position{10, 10, 7}),
          "HouseBrush apply should succeed");
  int houseTiles = 0;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      if (const auto *t = map.getTile(Position{10 + dx, 10 + dy, 7});
          t && t->isHouseTile()) {
        ++houseTiles;
      }
    }
  }
  require(houseTiles == 9, "HouseBrush 3x3 commit must paint all 9 tiles");

  // Modifiers::isForcePlace
  require(MapEditor::Brushes::Modifiers::isForcePlace(
              MapEditor::Brushes::Modifiers::Alt),
          "Alt is forcePlace");
  require(MapEditor::Brushes::Modifiers::isForcePlace(
              MapEditor::Brushes::Modifiers::Shift),
          "Shift is forcePlace");
  require(!MapEditor::Brushes::Modifiers::isForcePlace(0),
          "0 is not forcePlace");

  // WallDecoration preview must keep all 9 tiles (no perimeter stripping)
  auto wallBrushPtr = std::make_unique<MapEditor::Brushes::WallBrush>(
      "base_wall", 1000, registry);
  wallBrushPtr->addWallItem(MapEditor::Brushes::WallAlign::Pole, 1000, 1);
  auto *wallBrush = wallBrushPtr.get();
  registry.addBrush(std::move(wallBrushPtr));
  WallDecorationBrush wallDeco("test_deco", 2000, registry);
  wallDeco.addWallItem(MapEditor::Brushes::WallAlign::Pole, 2000, 1);
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      auto *t = map.getOrCreateTile(Position{20 + dx, 20 + dy, 7});
      auto w = std::make_unique<MapEditor::Domain::Item>(1000);
      w->setOwnerBrushId(registry.getBrushId(wallBrush));
      t->addItem(std::move(w));
    }
  }
  settings.setAutoBorder(false);
  auto decoPreview = factory.createProvider(&wallDeco, &settings, &map);
  decoPreview->updateCursorPosition(Position{20, 20, 7});
  const auto &decoTiles = decoPreview->getTiles();
  require(decoTiles.size() == 9,
          "WallDecoration 3x3 preview must cover all 9 tiles (not perimeter 8)");
}

void testOptionalSubtypeItemCreationAndRawPreview() {
  using MapEditor::Domain::ItemDefinition;
  using MapEditor::Domain::ItemGroup;
  MapEditor::Services::ClientDataService clientData;
  ItemDefinition normal; normal.server_id = 100; normal.client_id = 100;
  ItemDefinition fluid; fluid.server_id = 200; fluid.client_id = 200; fluid.group = ItemGroup::Fluid;
  ItemDefinition splash; splash.server_id = 300; splash.client_id = 300; splash.group = ItemGroup::Splash;
  ItemDefinition charged; charged.server_id = 400; charged.client_id = 400; charged.charges = 5;
  clientData.getMutableItemDefinitionStore().setItems({normal, fluid, splash, charged});

  BrushRegistry registry;
  registry.setClientDataService(&clientData);
  DrawContext ctx;
  ctx.brushRegistry = &registry;
  ctx.clientData = &clientData;

  auto iNormal = registry.createItem(100);
  auto iFluid = registry.createItem(200);
  auto iSplash = MapEditor::Brushes::Types::createTypedItem(ctx, 300);
  auto iCharged = MapEditor::Brushes::Types::createTypedItem(ctx, 400);
  auto iOverride = MapEditor::Brushes::Types::createTypedItem(ctx, 200, uint16_t{7});
  require(iNormal && iNormal->getCount() == 1, "normal item default subtype must be 1");
  require(iFluid && iFluid->getCount() == MapEditor::Domain::LIQUID_NONE,
          "fluid container default subtype must be LIQUID_NONE");
  require(iSplash && iSplash->getCount() == MapEditor::Domain::LIQUID_WATER,
          "splash default subtype must be LIQUID_WATER");
  require(iCharged && iCharged->getCharges() == 5, "charged item must get default charges=5");
  require(iOverride && iOverride->getCount() == 7, "explicit subtype override must be respected");

  BrushSettingsService settings;
  ChunkedMap map;
  MapEditor::Services::Preview::BrushPreviewFactory factory;
  auto *rawFluid = registry.getOrCreateRAWBrush(200);
  auto *rawSplash = registry.getOrCreateRAWBrush(300);
  auto fluidPrev = factory.createProvider(rawFluid, &settings, &map, &registry, &clientData);
  auto splashPrev = factory.createProvider(rawSplash, &settings, &map, &registry, &clientData);
  require(fluidPrev && !fluidPrev->getTiles().empty() &&
              fluidPrev->getTiles().front().items.front().subtype == MapEditor::Domain::LIQUID_NONE,
          "RAW fluid preview subtype must be LIQUID_NONE");
  require(splashPrev && !splashPrev->getTiles().empty() &&
              splashPrev->getTiles().front().items.front().subtype == MapEditor::Domain::LIQUID_WATER,
          "RAW splash preview subtype must be LIQUID_WATER");
}

} // namespace

int main() {
  try {
    testBrushSettingsServiceSizeAndFootprints();
    testVisibilityHelpers();
    testHotkeysCollisionFreeAndFormatting();
    testListenersReentrancyAndRandomizeDefault();
    testControllerLifecycleVariationSpaceAndSpawnIsolation();
    testOptionalSubtypeItemCreationAndRawPreview();
    BrushCoreOwnershipTests::runAll();
    std::cout << "BrushCoreTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "BrushCoreTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
