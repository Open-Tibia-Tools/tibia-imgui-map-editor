#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Outfit.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::UI;
using namespace MapEditor::UI::Properties;
using PropertiesUiTestSupport::activePopupTitle;
using PropertiesUiTestSupport::clickPopupAtY;
using PropertiesUiTestSupport::clickScreenPos;
using PropertiesUiTestSupport::findWindowByLeaf;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::MockDocumentSession;
using PropertiesUiTestSupport::openContextPopupAt;
using PropertiesUiTestSupport::pressKey;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using PropertiesUiTestSupport::tapPopupButton;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

void addExtendedItems(PropertiesTestFixture &fx) {
  ItemType pod{};
  pod.server_id = 35973;
  pod.client_id = 35973;
  pod.name = "podium of vigour";
  pod.item_type = ItemTypeEnum::Podium;
  fx.addItemTypeIfMissing(std::move(pod));

  ItemType sc{};
  sc.server_id = 34082;
  sc.client_id = 34082;
  sc.name = "soulcutter";
  sc.weapon_type = WeaponType::Sword;
  sc.classification = 4;
  fx.addItemTypeIfMissing(std::move(sc));

  ItemType book{};
  book.server_id = 1950;
  book.client_id = 1950;
  book.name = "book";
  book.flags =
      ItemFlag::CanReadText | ItemFlag::CanWriteText | ItemFlag::Pickupable;
  book.maxTextLen = 512;
  fx.addItemTypeIfMissing(std::move(book));
  fx.cd.rebuildItemIndexes();
}

void testItemCreatureSpawnAndAbaLifecycle() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  addExtendedItems(fx);

  ChunkedMap map;
  map.createNew(32, 32, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = OtbmVersion::V4,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
  MockDocumentSession doc(map, &fx.cd);

  const Position pos{4, 4, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(fx.makeItem(100));
  tile->addItem(fx.makeItem(2597));    // idx 0: Letter
  tile->addItem(fx.makeItem(1650));    // idx 1: Rotatable chair
  tile->addItem(fx.makeItem(2148, 5)); // idx 2: Stackable gold coin
  tile->addItem(fx.makeItem(35973));   // idx 3: Podium
  tile->addItem(fx.makeItem(34082));   // idx 4: Soulcutter
  tile->addItem(fx.makeItem(1950));    // idx 5: Book

  EntityPropertiesWindow win;
  ConfirmationDialog confirm;
  EntityPropertiesController ctrl;

  auto openTarget = [&](PropertyTarget t) {
    return ctrl.openForTarget(
        t, {.window = &win, .confirm_dialog = &confirm, .map = &map,
            .client_data = &fx.cd, .brushes = &fx.brushes, .session_id = 10,
            .map_mutation_epoch = doc.getMapMutationEpoch(),
            .show_notifications = false});
  };
  auto procCtx = [&](uint64_t sid = 10) {
    return EntityPropertiesController::ProcessContext{
        .window = &win, .confirm_dialog = &confirm, .document = &doc,
        .history = &doc, .client_data = &fx.cd, .brushes = &fx.brushes,
        .active_session_id = sid, .show_notifications = false};
  };

  require(openTarget({PropertyTargetKind::Item, pos,
                      tile->getItem(0)->getInstanceId()}) &&
              ctrl.isOpen() && win.isOpen(),
          "openForTarget must open non-modal EntityPropertiesWindow");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });

  // Hard error blocks commit (AID 50 invalid), valid commit + undo/redo
  ctrl.getItemEditMutable().action_id = 50;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(ctrl.isOpen() && ctrl.getValidation().hasErrors() &&
              tile->getItem(0)->getActionId() == 0,
          "Invalid AID must block commit and populate validation banner");

  ctrl.getItemEditMutable().action_id = 1234;
  ctrl.getItemEditMutable().text = "Hello Tibia";
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(0)->getActionId() == 1234 &&
              tile->getItem(0)->getText() == "Hello Tibia" && doc.canUndo() &&
              !doc.undo().empty() && tile->getItem(0)->getActionId() == 0 &&
              !doc.redo().empty() && tile->getItem(0)->getActionId() == 1234,
          "Valid item edit must commit, close, undo, and redo cleanly");

  // ABA + map_mutation_epoch_ auto-close
  require(openTarget({PropertyTargetKind::Item, pos,
                      tile->getItem(0)->getInstanceId()}),
          "Re-open item must succeed");
  tile->removeItem(0);
  tile->insertItem(0, fx.makeItem(2597));
  doc.bumpEpoch();
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  require(!ctrl.isOpen() && !win.isOpen(),
          "ABA replacement + epoch bump must auto-close EntityPropertiesWindow");

  // Rotate-to, Stackable Count, 3-col Podium, Soulcutter Tier, Book word-wrap & height
  require(openTarget({PropertyTargetKind::Item, pos,
                      tile->getItem(1)->getInstanceId()}),
          "open rotatable chair");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.getItemEditMutable().server_id = 1651u;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(1)->getServerId() == 1651u &&
              tile->getItem(1)->getType()->name == "wooden chair east" &&
              !doc.undo().empty() && tile->getItem(1)->getServerId() == 1650u,
          "Rotate-to commit must update server_id/type and undo cleanly");

  require(openTarget({PropertyTargetKind::Item, pos,
                      tile->getItem(2)->getInstanceId()}),
          "open stackable coin");
  ctrl.getItemEditMutable().count = 50;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(2)->getCount() == 50u,
          "stackable Count edit must commit cleanly");

  require(openTarget({PropertyTargetKind::Item, pos,
                      tile->getItem(3)->getInstanceId()}),
          "open 3-col Podium");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.handleWindowAction({.cancel_requested = true}, procCtx());

  require(openTarget({PropertyTargetKind::Item, pos,
                      tile->getItem(4)->getInstanceId()}),
          "open Soulcutter (OTBM v4)");
  ctrl.getItemEditMutable().tier = 3;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(4)->getTier() == 3u,
          "Soulcutter tier must commit on OTBM v4");

  require(openTarget({PropertyTargetKind::Item, pos,
                      tile->getItem(5)->getInstanceId()}),
          "open Book");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ImGuiWindow *ep_body = findWindowByLeaf("##EntityPropsBody");
  require(ep_body != nullptr && ep_body->Size.y >= 360.0f,
          "Writeable Properties default body height must fit >= 220px text box");
  const std::string long_text =
      "A very long single paragraph without explicit line breaks that wraps cleanly inside the viewport.\nSecond line preserved.";
  ctrl.getItemEditMutable().text = long_text;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(5)->getText() == long_text,
          "word-wrapped multiline text must preserve exact newlines verbatim");

  // Creature 4-direction + undo
  tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  require(openTarget({PropertyTargetKind::Creature, pos,
                      tile->getCreature()->getInstanceId()}),
          "open creature properties");
  for (int d = 0; d < 4; ++d) {
    ctrl.getCreatureEditMutable().direction = d;
    runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  }
  ctrl.getCreatureEditMutable().spawn_time = 180;
  ctrl.getCreatureEditMutable().direction = 1;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getCreature()->spawn_time == 180 &&
              tile->getCreature()->direction == 1 && !doc.undo().empty() &&
              tile->getCreature()->spawn_time == 60,
          "Creature edit must commit and undo cleanly");

  // Spawn split radius + cancelIfSession mismatch guard
  tile->setSpawn(
      std::make_unique<Spawn>(pos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));
  require(openTarget({PropertyTargetKind::Spawn, pos,
                      tile->getSpawn()->getInstanceId()}),
          "open spawn properties");
  ctrl.cancelIfSession(99, &win, &confirm);
  require(ctrl.isOpen(), "cancelIfSession must ignore mismatched session ID");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.getSpawnEditMutable().radius = 6;
  ctrl.getSpawnEditMutable().npc_radius = 4;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getSpawn()->radius == 6 &&
              tile->getSpawn()->npc_radius == 4 && !doc.undo().empty() &&
              tile->getSpawn()->radius == 3 && tile->getSpawn()->npc_radius == 2,
          "Spawn edit must commit split radii and undo cleanly");
}

void testTeleportEyedropperAndUidDoorConflicts() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos_a{2, 2, 7}, pos_b{9, 9, 7};
  const Position tp_pos{5, 5, 7}, walkable_dest{8, 8, 7}, void_dest{12, 12, 7};
  map.getOrCreateTile(walkable_dest)->setGround(fx.makeItem(100));

  auto house = std::make_unique<House>(1);
  house->addTile(pos_a);
  house->addTile(pos_b);
  map.addHouse(std::move(house));

  Tile *tile_a = map.getOrCreateTile(pos_a);
  tile_a->setHouseId(1);
  tile_a->setGround(fx.makeItem(100));
  auto item_a = fx.makeItem(2376);
  item_a->setUniqueId(5555);
  tile_a->addItem(std::move(item_a));
  auto door_a = fx.makeItem(1209);
  door_a->setDoorId(7);
  tile_a->addItem(std::move(door_a));

  Tile *tile_b = map.getOrCreateTile(pos_b);
  tile_b->setHouseId(1);
  tile_b->setGround(fx.makeItem(100));
  tile_b->addItem(fx.makeItem(2376));
  tile_b->addItem(fx.makeItem(1209));

  Tile *tp_tile = map.getOrCreateTile(tp_pos);
  tp_tile->setGround(fx.makeItem(100));
  tp_tile->addItem(fx.makeItem(1387));

  PropertyUniquenessIndex uid_index;
  uid_index.rebuild(map);
  doc.setUniquenessIndex(&uid_index);

  EntityPropertiesWindow win;
  ConfirmationDialog confirm;
  EntityPropertiesController ctrl;
  std::optional<Position> jumped_to;

  auto openTgt = [&](PropertyTarget tgt) {
    return ctrl.openForTarget(
        tgt, {.window = &win, .confirm_dialog = &confirm, .map = &map,
              .client_data = &fx.cd, .brushes = &fx.brushes,
              .uniqueness_index = &uid_index, .session_id = 30,
              .map_mutation_epoch = doc.getMapMutationEpoch(),
              .show_notifications = false});
  };
  auto procCtx = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win, .confirm_dialog = &confirm, .document = &doc,
        .history = &doc, .client_data = &fx.cd, .brushes = &fx.brushes,
        .uniqueness_index = &uid_index, .active_session_id = 30,
        .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
        .show_notifications = false};
  };
  auto step = [&]() { runImGuiFrame([&]() { ctrl.processFrame(procCtx()); }); };

  // FE-3: opening with teleport_picking_active must not steal focus to ##PosX,
  // and same-frame cancelTeleportPicking() + Esc keeps window & edits open
  require(openTgt({PropertyTargetKind::Item, tp_pos,
                   tp_tile->getItem(0)->getInstanceId()}),
          "open teleport properties");
  ctrl.startTeleportPicking();
  step();
  step();
  require(ctrl.isPickingTeleportDestination() && !ImGui::GetIO().WantTextInput,
          "opening with teleport_picking_active must not focus ##PosX");

  ctrl.getItemEditMutable().action_id = 2345;
  ctrl.cancelTeleportPicking();
  pressKey(step, ImGuiKey_Escape);
  require(ctrl.isOpen() && win.isOpen() && ctrl.getItemEdit().action_id == 2345,
          "same-frame cancelTeleportPicking + Esc must keep window and edits open");
  pressKey(step, ImGuiKey_Escape);
  require(!ctrl.isOpen() && !win.isOpen(),
          "next-frame Esc after picking ended must close EntityPropertiesWindow");

  // Eyedropper Esc cancel, LMB pick, Go To, void warning safe-Esc, walkable commit
  require(openTgt({PropertyTargetKind::Item, tp_pos,
                   tp_tile->getItem(0)->getInstanceId()}),
          "reopen teleport properties");
  ctrl.handleWindowAction({.pick_teleport_on_map = true}, procCtx());
  require(ctrl.isPickingTeleportDestination(), "eyedropper activates");
  step();
  pressKey(step, ImGuiKey_Escape);
  require(!ctrl.isPickingTeleportDestination() && ctrl.isOpen() && win.isOpen(),
          "Esc during picking cancels picking keeping window open");

  ctrl.handleWindowAction({.pick_teleport_on_map = true}, procCtx());
  require(ctrl.handleTeleportPickClick(void_dest) &&
              !ctrl.isPickingTeleportDestination() &&
              ctrl.getItemEdit().teleport_dest == void_dest,
          "handleTeleportPickClick fills destination and exits pick mode");
  ctrl.handleWindowAction({.go_to_teleport = true}, procCtx());
  require(jumped_to == void_dest && ctrl.isOpen(),
          "Go To teleport invokes callback keeping window open");

  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  step();
  require(confirm.isOpen() &&
              activePopupTitle() == "Invalid Teleport Destination",
          "void teleport triggers InvalidTeleportDest warning");
  pressKey(step, ImGuiKey_Escape);
  require(!confirm.isOpen() && ctrl.isOpen() &&
              tp_tile->getItem(0)->getTeleportDestination() == nullptr,
          "safe Esc on InvalidTeleportDest must NOT save");

  ctrl.handleWindowAction({.pick_teleport_on_map = true}, procCtx());
  require(ctrl.handleTeleportPickClick(walkable_dest),
          "picking walkable tile succeeds");
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tp_tile->getItem(0)->getTeleportDestination() &&
              *tp_tile->getItem(0)->getTeleportDestination() == walkable_dest,
          "walkable teleport destination commits cleanly");

  // BE-1 UID conflict [Save Anyway] [Go To Conflict] [Cancel]
  require(openTgt({PropertyTargetKind::Item, pos_b,
                   tile_b->getItem(0)->getInstanceId()}),
          "open item B for UID conflict");
  ctrl.getItemEditMutable().unique_id = 5555;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  step();
  require(confirm.isOpen() && activePopupTitle() == "Duplicate Unique ID",
          "BE-1 UID conflict must open Duplicate Unique ID confirmation");

  jumped_to.reset();
  tapPopupButton(step, 1); // Go To Conflict
  require(!confirm.isOpen() && jumped_to == pos_a && ctrl.isOpen() &&
              win.isOpen() && tile_b->getItem(0)->getUniqueId() == 0,
          "Go To Conflict jumps to pos_a keeping EntityPropertiesWindow open");

  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  step();
  require(confirm.isOpen(), "second commit re-opens UID conflict warning");
  tapPopupButton(step, 0); // Save Anyway
  require(!confirm.isOpen() && !ctrl.isOpen() &&
              tile_b->getItem(0)->getUniqueId() == 5555 &&
              uid_index.findConflict(5555, pos_b,
                                     tile_b->getItem(0)->getInstanceId()) ==
                  pos_a &&
              uid_index.findConflict(5555, pos_a,
                                     tile_a->getItem(0)->getInstanceId()) ==
                  pos_b,
          "Save Anyway commits duplicate UID and updates index");

  // DuplicateDoorId warning offers Go To Conflict
  require(openTgt({PropertyTargetKind::Item, pos_b,
                   tile_b->getItem(1)->getInstanceId()}),
          "open door B for DoorId conflict");
  ctrl.getItemEditMutable().door_id = 7;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  step();
  require(confirm.isOpen() && activePopupTitle() == "Duplicate Door ID",
          "DuplicateDoorId warning must open Duplicate Door ID confirmation");
  jumped_to.reset();
  tapPopupButton(step, 1); // Go To Conflict
  require(!confirm.isOpen() && jumped_to == pos_a && ctrl.isOpen() &&
              win.isOpen() && tile_b->getItem(1)->getDoorId() == 0,
          "DuplicateDoorId Go To Conflict jumps to pos_a keeping window open");
  ctrl.cancel(&win, &confirm);
  step();
}

void testSpawnTwoColumnRosterAndUnsavedSwitchGuards() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  MockDocumentSession doc(map, &fx.cd);

  BrushRegistry brushes;
  brushes.setClientDataService(&fx.cd);
  IBrush *amazon_brush = brushes.upsertCreatureBrush("Amazon", Outfit{}, false);
  require(amazon_brush != nullptr, "Amazon creature brush registered");
  BrushController brush_ctrl;
  brush_ctrl.setBrushRegistry(&brushes);
  brush_ctrl.initialize(&map, &doc.getHistoryManager(), &fx.cd);
  AppLogic::CanvasModeCoordinator mode_coord(brush_ctrl, {});

  const Position sp_pos{20, 20, 7}, c1_pos{21, 20, 7}, c2_pos{20, 22, 7},
      ext_pos{28, 28, 7};
  Tile *sp_tile = map.getOrCreateTile(sp_pos);
  sp_tile->setGround(fx.makeItem(100));
  sp_tile->addItem(fx.makeItem(2376)); // Sword for Item switch guard
  sp_tile->addItem(fx.makeItem(1988)); // Backpack for Container switch guard
  sp_tile->setSpawn(std::make_unique<Spawn>(sp_pos, 3));

  Tile *c1_tile = map.getOrCreateTile(c1_pos);
  c1_tile->setGround(fx.makeItem(100));
  c1_tile->setCreature(std::make_unique<Creature>("Amazon", 60, 2, false));
  Tile *c2_tile = map.getOrCreateTile(c2_pos);
  c2_tile->setGround(fx.makeItem(100));
  c2_tile->setCreature(std::make_unique<Creature>("Sam", 75, 1, true));

  Tile *ext_tile = map.getOrCreateTile(ext_pos);
  ext_tile->setGround(fx.makeItem(100));
  auto ext_sw = fx.makeItem(2376);
  ext_sw->setUniqueId(6000);
  ext_tile->addItem(std::move(ext_sw));

  const uint64_t sword_id = sp_tile->getItem(0)->getInstanceId();
  const uint64_t bp_id = sp_tile->getItem(1)->getInstanceId();
  const uint64_t sp_id = sp_tile->getSpawn()->getInstanceId();
  const uint64_t c1_id = c1_tile->getCreature()->getInstanceId();

  PropertyUniquenessIndex uid_index;
  uid_index.rebuild(map);
  doc.setUniquenessIndex(&uid_index);

  EntityPropertiesWindow win;
  ConfirmationDialog confirm;
  UI::Dialogs::FindItemDialog find_dlg;
  EntityPropertiesController ctrl;
  std::optional<Position> jumped_pos;
  const MapContextActionDispatcher::Context dispatch_ctx{
      .document = &doc, .history = &doc, .session_id = 91,
      .client_data = &fx.cd, .brush_controller = &brush_ctrl,
      .brush_registry = &brushes, .mode_coordinator = &mode_coord,
      .on_jump_to_pos = [&](const Position &p) { jumped_pos = p; },
      .show_notifications = false};

  auto openTgt = [&](PropertyTarget t) {
    return ctrl.openForTarget(
        t, {.window = &win, .confirm_dialog = &confirm,
            .find_item_dialog = &find_dlg, .map = &map,
            .client_data = &fx.cd, .brushes = &brushes,
            .uniqueness_index = &uid_index, .session_id = 91,
            .map_mutation_epoch = doc.getMapMutationEpoch(),
            .show_notifications = false});
  };
  auto procCtx = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win, .confirm_dialog = &confirm,
        .find_item_dialog = &find_dlg, .document = &doc, .history = &doc,
        .client_data = &fx.cd, .brushes = &brushes,
        .brush_controller = &brush_ctrl, .uniqueness_index = &uid_index,
        .active_session_id = 91,
        .on_jump_to_pos = [&](const Position &p) { jumped_pos = p; },
        .on_context_action =
            [&](const MapContextAction &act) {
              return MapContextActionDispatcher::dispatch(act, dispatch_ctx);
            },
        .show_notifications = false};
  };
  auto step = [&]() { runImGuiFrame([&]() { ctrl.processFrame(procCtx()); }); };

  // 1. Spawn 2-col roster: click jumps, inline Trash marks, batch skips marked, Restore unmarks, Cancel rolls back
  require(openTgt({PropertyTargetKind::Spawn, sp_pos, sp_id}) &&
              ctrl.getSpawnEdit().creature_edits.size() == 2u &&
              ctrl.getSpawnEdit().creature_edits[0].name == "Amazon" &&
              ctrl.getSpawnEdit().creature_edits[1].name == "Sam",
          "Spawn controller populates sorted creature_edits");
  ApplyDocumentDarkTheme();
  step();
  ApplyDocumentLightTheme();
  step();

  ImGuiWindow *scroll_win = findWindowContaining("##SpawnCreaturesScroll");
  ImGuiWindow *panel_win = findWindowContaining("##EntityPropsSpawnCreatures");
  require(scroll_win != nullptr && panel_win != nullptr,
          "Spawn 2-col child windows exist");
  const float row0_x = scroll_win->InnerRect.Min.x + 40.0f;
  const float row0_y = scroll_win->DC.CursorStartPos.y + 18.0f;
  const float trash_x = scroll_win->InnerRect.Max.x - 12.0f;

  jumped_pos.reset();
  clickScreenPos(step, row0_x, row0_y);
  require(jumped_pos == c1_pos && ctrl.isOpen(),
          "clicking creature row calls on_jump_to_pos keeping window open");

  clickScreenPos(step, trash_x, row0_y);
  require(ctrl.getSpawnEdit().creature_edits[0].marked_for_delete &&
              c1_tile->hasCreature(),
          "inline Trash marks creature for deferred delete without mutating map");

  win.setBatchSpawnTime(140);
  const float btn_x = panel_win->InnerRect.Max.x - 40.0f;
  const float btn_y =
      panel_win->DC.CursorStartPos.y + ImGui::GetTextLineHeight() + 18.0f;
  clickScreenPos(step, btn_x, btn_y);
  require(ctrl.getSpawnEdit().creature_edits[0].spawn_time == 60 &&
              ctrl.getSpawnEdit().creature_edits[1].spawn_time == 140,
          "Change all spawn time skips marked_for_delete entries");

  clickScreenPos(step, trash_x, row0_y); // Restore
  require(!ctrl.getSpawnEdit().creature_edits[0].marked_for_delete,
          "clicking Restore unmarks creature");
  clickScreenPos(step, btn_x, btn_y);
  require(ctrl.getSpawnEdit().creature_edits[0].spawn_time == 140 &&
              ctrl.getSpawnEdit().creature_edits[1].spawn_time == 140,
          "Change all spawn time updates all active entries");
  ctrl.getSpawnEditMutable().creature_edits[0].marked_for_delete = true;
  ctrl.handleWindowAction({.cancel_requested = true}, procCtx());
  require(!ctrl.isOpen() && !doc.canUndo() && c1_tile->hasCreature() &&
              c1_tile->getCreature()->spawn_time == 60 &&
              c2_tile->getCreature()->spawn_time == 75,
          "Cancel discards deferred delete + batch edits with zero map changes");

  // 2. 6-item per-creature RMB context menu
  require(openTgt({PropertyTargetKind::Spawn, sp_pos, sp_id}), "reopen Spawn");
  step();
  scroll_win = findWindowContaining("##SpawnCreaturesScroll");
  require(scroll_win != nullptr, "scroll window ready for RMB");
  const float mh = ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
  const float r0y = scroll_win->DC.CursorStartPos.y + 18.0f;

  jumped_pos.reset();
  ImGuiWindow *menu = openContextPopupAt(step, row0_x, r0y);
  require(menu != nullptr, "RMB opens creature context popup");
  clickPopupAtY(step, menu, menu->DC.CursorStartPos.y + mh * 1.5f);
  require(jumped_pos == c1_pos, "RMB Center on Map jumps to creature");

  menu = openContextPopupAt(step, row0_x, r0y);
  clickPopupAtY(step, menu, menu->DC.CursorStartPos.y + mh * 2.5f);
  require(brush_ctrl.getCurrentBrush() == amazon_brush,
          "RMB Select Creature Brush activates Amazon brush");

  menu = openContextPopupAt(step, row0_x, r0y);
  clickPopupAtY(step, menu, menu->DC.CursorStartPos.y + mh * 3.5f + 8.0f);
  require(std::string_view(ImGui::GetClipboardText()) == "Amazon",
          "RMB Copy Name copies creature name");

  menu = openContextPopupAt(step, row0_x, r0y);
  clickPopupAtY(step, menu, menu->DC.CursorStartPos.y + mh * 4.5f + 8.0f);
  require(std::string_view(ImGui::GetClipboardText()) == "21, 20, 7",
          "RMB Copy Position copies formatted position");

  menu = openContextPopupAt(step, row0_x, r0y);
  clickPopupAtY(step, menu, menu->DC.CursorStartPos.y + mh * 0.5f);
  require(ctrl.isOpen() && !confirm.isOpen() &&
              ctrl.getTarget().kind == PropertyTargetKind::Creature &&
              ctrl.getTarget().pos == c1_pos,
          "clean RMB Properties... switches directly to Creature Properties");

  // 3. Unsaved Changes switch guard across all 4 entity types
  // (a) Spawn: Cancel (Esc), Discard & Open, Save & Open (with deferred delete + 1-step Undo)
  require(openTgt({PropertyTargetKind::Spawn, sp_pos, sp_id}), "open Spawn guard");
  ctrl.getSpawnEditMutable().radius = 6;
  ctrl.handleWindowAction(
      {.open_entity_properties =
           PropertyTarget{PropertyTargetKind::Creature, c1_pos, c1_id}},
      procCtx());
  step();
  require(confirm.isOpen() && activePopupTitle() == "Unsaved Changes",
          "unsaved Spawn edits open Unsaved Changes confirmation");

  pressKey(step, ImGuiKey_Escape);
  require(!confirm.isOpen() && ctrl.isOpen() &&
              ctrl.getTarget().kind == PropertyTargetKind::Spawn &&
              ctrl.getSpawnEdit().radius == 6 && sp_tile->getSpawn()->radius == 3,
          "Cancelling unsaved guard keeps Spawn open with edits intact");

  ctrl.handleWindowAction(
      {.open_entity_properties =
           PropertyTarget{PropertyTargetKind::Creature, c1_pos, c1_id}},
      procCtx());
  step();
  tapPopupButton(step, 1); // Discard & Open
  require(!confirm.isOpen() && ctrl.isOpen() &&
              ctrl.getTarget().kind == PropertyTargetKind::Creature &&
              sp_tile->getSpawn()->radius == 3,
          "Discard & Open on Spawn discards edits and opens Creature");

  require(openTgt({PropertyTargetKind::Spawn, sp_pos, sp_id}),
          "reopen Spawn for Save & Open");
  ctrl.getSpawnEditMutable().radius = 5;
  ctrl.getSpawnEditMutable().creature_edits[0].spawn_time = 110;
  ctrl.getSpawnEditMutable().creature_edits[1].marked_for_delete = true;
  ctrl.handleWindowAction(
      {.open_entity_properties =
           PropertyTarget{PropertyTargetKind::Creature, c1_pos, c1_id}},
      procCtx());
  step();
  tapPopupButton(step, 0); // Save & Open
  require(!confirm.isOpen() && ctrl.isOpen() &&
              ctrl.getTarget().kind == PropertyTargetKind::Creature &&
              sp_tile->getSpawn()->radius == 5 &&
              c1_tile->getCreature()->spawn_time == 110 &&
              !c2_tile->hasCreature(),
          "Save & Open commits Spawn edits + delete and opens Creature");
  ctrl.cancel(&win, &confirm);
  require(!doc.undo().empty() && sp_tile->getSpawn()->radius == 3 &&
              c1_tile->getCreature()->spawn_time == 60 && c2_tile->hasCreature(),
          "1-step Undo reverts Spawn Save & Open commit");

  // (b) Dirty Item -> Save & Open runs full validation warning pipeline before switching
  require(openTgt({PropertyTargetKind::Item, sp_pos, sword_id}), "open Item guard");
  ctrl.getItemEditMutable().unique_id = 6000;
  ctrl.handleWindowAction(
      {.open_entity_properties =
           PropertyTarget{PropertyTargetKind::Creature, c1_pos, c1_id}},
      procCtx());
  step();
  require(confirm.isOpen() && activePopupTitle() == "Unsaved Changes",
          "switching from dirty Item shows Unsaved Changes");
  tapPopupButton(step, 0); // Save & Open -> triggers DuplicateUniqueId warning
  step();
  require(confirm.isOpen() && activePopupTitle() == "Duplicate Unique ID" &&
              ctrl.getTarget().instance_id == sword_id,
          "Save & Open must run full validation warning pipeline before switching");
  tapPopupButton(step, 0); // Save Anyway -> commits & opens Creature
  require(ctrl.isOpen() &&
              ctrl.getTarget().kind == PropertyTargetKind::Creature &&
              ctrl.getTarget().instance_id == c1_id &&
              sp_tile->getItem(0)->getUniqueId() == 6000u,
          "confirming warning after Save & Open commits item and opens target");

  // (c) Dirty Creature -> Discard & Open
  ctrl.getCreatureEditMutable().spawn_time = 222;
  ctrl.handleWindowAction(
      {.open_entity_properties =
           PropertyTarget{PropertyTargetKind::Item, sp_pos, sword_id}},
      procCtx());
  step();
  require(confirm.isOpen() && activePopupTitle() == "Unsaved Changes",
          "switching from dirty Creature shows Unsaved Changes");
  tapPopupButton(step, 1); // Discard & Open
  require(ctrl.isOpen() && ctrl.getTarget().kind == PropertyTargetKind::Item &&
              c1_tile->getCreature()->spawn_time == 60,
          "Discard & Open on Creature discards edit and switches to Item");

  // (d) Dirty Container -> triggers Unsaved Changes guard
  require(openTgt({PropertyTargetKind::Item, sp_pos, bp_id}), "open Container guard");
  ctrl.getItemEditMutable().action_id = 3456;
  ctrl.handleWindowAction(
      {.open_entity_properties =
           PropertyTarget{PropertyTargetKind::Creature, c1_pos, c1_id}},
      procCtx());
  step();
  require(confirm.isOpen() && activePopupTitle() == "Unsaved Changes",
          "switching from dirty Container shows Unsaved Changes");
  ctrl.cancel(&win, &confirm, &find_dlg);
  step();

  // (e) Pre-existing invalid values on untouched Item/Spawn do NOT falsely
  // trigger Unsaved Changes; user-entered invalid edits DO trigger it.
  sp_tile->getItem(0)->setActionId(50);
  require(openTgt({PropertyTargetKind::Item, sp_pos, sword_id}),
          "open legacy Item with pre-existing invalid AID=50");
  ctrl.handleWindowAction(
      {.open_entity_properties =
           PropertyTarget{PropertyTargetKind::Spawn, sp_pos, sp_id}},
      procCtx());
  step();
  require(!confirm.isOpen() && ctrl.isOpen() &&
              ctrl.getTarget().kind == PropertyTargetKind::Spawn,
          "untouched Item with pre-existing invalid AID must switch without prompt");

  sp_tile->getSpawn()->radius = 25; // > default max_spawn_radius (15)
  require(openTgt({PropertyTargetKind::Spawn, sp_pos, sp_id}),
          "open legacy Spawn with pre-existing out-of-range radius");
  ctrl.handleWindowAction(
      {.open_entity_properties =
           PropertyTarget{PropertyTargetKind::Creature, c1_pos, c1_id}},
      procCtx());
  step();
  require(!confirm.isOpen() && ctrl.isOpen() &&
              ctrl.getTarget().kind == PropertyTargetKind::Creature,
          "untouched Spawn with pre-existing out-of-range radius must switch without prompt");

  sp_tile->getSpawn()->radius = 3;
  require(openTgt({PropertyTargetKind::Spawn, sp_pos, sp_id}),
          "open valid Spawn before entering invalid edit");
  ctrl.getSpawnEditMutable().radius = 99;
  ctrl.handleWindowAction(
      {.open_entity_properties =
           PropertyTarget{PropertyTargetKind::Creature, c1_pos, c1_id}},
      procCtx());
  step();
  require(confirm.isOpen() && activePopupTitle() == "Unsaved Changes",
          "user-entered invalid Spawn edit must trigger Unsaved Changes prompt");
  ctrl.cancel(&win, &confirm, &find_dlg);
  step();
}

} // namespace

int main() {
  try {
    testItemCreatureSpawnAndAbaLifecycle();
    testTeleportEyedropperAndUidDoorConflicts();
    testSpawnTwoColumnRosterAndUnsavedSwitchGuards();
    std::cout << "EntityPropertiesUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "EntityPropertiesUiTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
