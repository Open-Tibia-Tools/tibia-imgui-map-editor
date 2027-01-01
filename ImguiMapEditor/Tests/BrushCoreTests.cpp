#include "Core/KeyCodes.h"
#include <array>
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
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FluidColorMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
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
#include "Tests/TestEntry.h"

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
using MapEditor::Core::KeyCode;
using MapEditor::Core::KeyMod;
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
  std::set<std::pair<KeyCode, KeyMod>> seen;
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
  require(service.getCachedOffsets().size() == 9, "Square r=1 should be 9");

  service.setBrushShape(BrushShape::Circle);
  require(service.getCachedOffsets().size() == 5, "Circle r=1 should be 5");

  service.setStandardSize(2);
  service.increaseSize();
  require(service.getStandardSize() == 4, "Legacy step 2 -> 4");
  service.increaseSize();
  require(service.getStandardSize() == 6, "Legacy step 4 -> 6");
  service.decreaseSize();
  require(service.getStandardSize() == 4, "Legacy step 6 -> 4");

  service.setBrushShape(BrushShape::Circle);
  service.setBrushSizeAxes(1, 1);
  require(service.getCachedOffsets(true).size() == 9,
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

  constexpr std::array<KeyCode, 10> kDigitKeys = {
      KeyCode::Num0, KeyCode::Num1, KeyCode::Num2, KeyCode::Num3, KeyCode::Num4,
      KeyCode::Num5, KeyCode::Num6, KeyCode::Num7, KeyCode::Num8, KeyCode::Num9,
  };
  for (size_t slot = 0; slot < kDigitKeys.size(); ++slot) {
    const auto suffix = std::to_string(slot);
    const KeyCode digitKey = kDigitKeys[slot];
    require(defaults.findByAction("BRUSH_SLOT_" + suffix) == nullptr &&
                defaults.findByAction("BRUSH_STORE_SLOT_" + suffix) == nullptr &&
                defaults.findByKey(digitKey, KeyMod::None) == nullptr &&
                defaults.findByKey(digitKey, KeyMod::Control) == nullptr,
            "All BRUSH_SLOT_0..9 / BRUSH_STORE_SLOT_0..9 must be removed");
  }

  const auto *zoomReset = defaults.findByAction("ZOOM_RESET");
  require(zoomReset && zoomReset->key == KeyCode::Num0 &&
              zoomReset->mods == (KeyMod::Control | KeyMod::Shift),
          "ZOOM_RESET must bind Ctrl+Shift+0");

  const auto *showShade = defaults.findByAction("SHOW_SHADE");
  require(showShade && showShade->key == KeyCode::F9 &&
              showShade->mods == KeyMod::None,
          "SHOW_SHADE must bind F9");

  require(defaults.findByAction("BRUSH_RESTORE_LAST") == nullptr &&
              defaults.findByKey(KeyCode::Q, KeyMod::None) == nullptr,
          "BRUSH_RESTORE_LAST (Q) must be removed");

  require(defaults.findConflictAction(
              HotkeyBinding{"", KeyCode::Z, KeyMod::Control | KeyMod::Alt, ""})
              .empty(),
          "findConflictAction must use exact modifier equality");
  require(defaults.findConflictAction(
              HotkeyBinding{"", KeyCode::Z, KeyMod::Control, ""}) == "UNDO",
          "findConflictAction must detect exact Ctrl+Z match");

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

  // Primary-modifier isolation in findByKey() & non-"?" formatShortcut() across all defaults.
  {
    const auto *ctrlZ = defaults.findByKey(KeyCode::Z, KeyMod::Control);
    const auto *ctrlShiftZ =
        defaults.findByKey(KeyCode::Z, KeyMod::Control | KeyMod::Shift);
    require(ctrlZ && ctrlZ->action_id == "UNDO", "Ctrl+Z must bind UNDO");
    require(!ctrlShiftZ || ctrlShiftZ->action_id != "UNDO",
            "Ctrl+Shift+Z must never match Ctrl+Z (UNDO)");

    const auto *ctrlS = defaults.findByKey(KeyCode::S, KeyMod::Control);
    const auto *ctrlShiftS =
        defaults.findByKey(KeyCode::S, KeyMod::Control | KeyMod::Shift);
    require(ctrlS && ctrlS->action_id == "SAVE", "Ctrl+S must bind SAVE");
    require(!ctrlShiftS || ctrlShiftS->action_id != "SAVE",
            "Ctrl+Shift+S must never match Ctrl+S (SAVE)");

    const auto *plainA = defaults.findByKey(KeyCode::A, KeyMod::None);
    const auto *ctrlA = defaults.findByKey(KeyCode::A, KeyMod::Control);
    require(plainA && (!ctrlA || ctrlA->action_id != plainA->action_id),
            "Ctrl+A must never match plain A binding");

    const auto *plainX = defaults.findByKey(KeyCode::X, KeyMod::None);
    const auto *shiftX = defaults.findByKey(KeyCode::X, KeyMod::Shift);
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
                  (KeyMod::Control | KeyMod::Shift),
          "data/hotkeys.toml ZOOM_RESET must be Ctrl+Shift+0");

  require(HotkeyRegistry::formatShortcut(
              HotkeyBinding{"INC", KeyCode::LeftBracket, KeyMod::None, "brush"}) == "[",
          "formatShortcut LEFT_BRACKET");
  require(HotkeyRegistry::formatShortcut(
              HotkeyBinding{"DEC", KeyCode::RightBracket, KeyMod::None, "brush"}) == "]",
          "formatShortcut RIGHT_BRACKET");
  require(HotkeyRegistry::formatShortcut(
              HotkeyBinding{"SPC", KeyCode::Space, KeyMod::None, "brush"}) == "Space",
          "formatShortcut SPACE");
  require(HotkeyRegistry::formatShortcut(
              HotkeyBinding{"F9", KeyCode::F9, KeyMod::None, "view"}) == "F9",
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

  // Reversed destruction order: BrushSettingsService destroyed before
  // BrushController, PreviewService, BrushRegistry, and built-in brushes.
  {
    using MapEditor::Brushes::CreatureBrush;
    using MapEditor::Brushes::DrawContext;
    using MapEditor::Brushes::GroundBrush;
    using MapEditor::Domain::Item;
    using MapEditor::Domain::ItemGroup;
    using MapEditor::Domain::ItemType;
    using MapEditor::Domain::Outfit;
    using MapEditor::Services::ClientDataService;
    ChunkedMap revMap;
    revMap.createNew(16, 16, 1098);
    HistoryManager revHistory;
    ClientDataService revCd;
    std::vector<ItemType> items;
    ItemType groundType;
    groundType.server_id = 100;
    groundType.client_id = 100;
    groundType.group = ItemGroup::Ground;
    items.push_back(groundType);
    revCd.setItems(std::move(items));
    revMap.getOrCreateTile({2, 2, 7})->emplaceGround(
        100, revCd.getItemTypeByServerId(100));
    auto *t3 = revMap.getOrCreateTile({3, 3, 7});
    t3->emplaceGround(100, revCd.getItemTypeByServerId(100));
    t3->addItemDirect(std::make_unique<Item>(200));

    BrushRegistry revRegistry;
    revRegistry.setClientDataService(&revCd);
    Outfit outfit{};
    outfit.lookType = 128;
    auto creaturePtr = std::make_unique<CreatureBrush>("RevOrc", outfit, false);
    auto *creatureBrush = creaturePtr.get();
    revRegistry.addBrush(std::move(creaturePtr));
    auto groundPtr =
        std::make_unique<GroundBrush>("rev_ground", 100, revRegistry);
    groundPtr->addGroundItem(100, 10);
    auto *groundBrush = groundPtr.get();
    revRegistry.addBrush(std::move(groundPtr));

    PreviewService outlivingPreview;
    BrushPreviewFactory revFactory;
    BrushController outlivingController;
    outlivingController.initialize(&revMap, &revHistory, &revCd);
    outlivingController.setBrushRegistry(&revRegistry);
    outlivingController.setPreviewService(&outlivingPreview);
    outlivingController.setPreviewFactory(&revFactory);
    {
      BrushSettingsService scopedSettings;
      scopedSettings.setAutoCreateSpawn(true);
      outlivingController.setBrushSettingsService(&scopedSettings);
      require(outlivingController.getBrushSettingsService() == &scopedSettings,
              "Precondition: BrushController bound to scopedSettings");
      ::TestHarness::setTestBrush(outlivingController, creatureBrush);
      require(creatureBrush->canDraw(revMap, {2, 2, 7}),
              "Selected CreatureBrush must see scoped auto_create_spawn");
      ::TestHarness::setTestBrush(outlivingController, groundBrush);
      require(!creatureBrush->canDraw(revMap, {2, 2, 7}),
              "Unselected CreatureBrush must clear stale settings pointer");
      require(outlivingPreview.hasPreview(),
              "Precondition: GroundBrush preview active before settings die");
    }
    require(outlivingController.getBrushSettingsService() == nullptr,
            "Destroying BrushSettingsService must detach from BrushController");
    require(!outlivingPreview.hasPreview(),
            "Destroying BrushSettingsService must clear active preview");
    outlivingPreview.prepare();
    require(outlivingController.getSpawnBrush()->draw(
                revMap, revMap.getTile({2, 2, 7}), DrawContext{}) &&
                outlivingController.getEraserBrush()->draw(
                    revMap, revMap.getTile({3, 3, 7}), DrawContext{}),
            "Built-in SpawnBrush and EraserBrush must work safely after settings detach");
  }

  // Listener resilience during ~BrushSettingsService(): re-entrant remove and
  // throwing onDestroying callback must not prevent later listeners detaching.
  {
    int cDestroyed = 0;
    {
      BrushSettingsService destroyingService;
      BrushSettingsService::ListenerId idA = 0;
      idA = destroyingService.addSettingsChangedListener(
          []() {},
          [&]() { destroyingService.removeSettingsChangedListener(idA); });
      destroyingService.addSettingsChangedListener(
          []() {},
          []() { throw std::runtime_error("test onDestroying failure"); });
      destroyingService.addSettingsChangedListener(
          []() {}, [&]() { ++cDestroyed; });
    }
    require(cDestroyed == 1,
            "Later onDestroying listener must run despite re-entrant remove and throw");
  }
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
  require(doodadA.getVariation() == 0u && controller.isPaintMode() &&
              controller.getSelectedBrush() == &doodadA &&
              controller.getActivePaintBrush() == &doodadA,
          "Initial brush activation must enter Paint mode at variation 0");
  controller.setBrushVariation(1);
  require(doodadA.getVariation() == 1u && controller.isPaintMode(),
          "setBrushVariation updates variation while staying in Paint mode");
  controller.cycleBrushVariation(1);
  require(doodadA.getVariation() == 2u && controller.isPaintMode(),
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
  doodadPreview.prepare();
  const auto &tilesAfterThickness = doodadPreview.getTiles();
  require(doodadPreview.getContentRevision() > revBeforeThickness &&
              tilesAfterThickness.size() > tilesBeforeThickness.size(),
          "DoodadBrushPreviewProvider must observe thickness updates");
  settings.setStandardSize(0);

  // Switch A -> B -> A preserves A's variation; Space (toggleSelectionTool)
  // toggles between Select mode and the active brush.
  ::TestHarness::setTestBrush(controller, &brushB);
  require(brushB.getVariation() == 0u &&
              controller.getCurrentBrush() == &brushB,
          "Brush B starts active at variation 0");
  ::TestHarness::setTestBrush(controller, &doodadA);
  require(doodadA.getVariation() == 2u,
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
  decoPreview->prepare();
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

TME_TEST_MAIN(BrushCoreTests) {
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
