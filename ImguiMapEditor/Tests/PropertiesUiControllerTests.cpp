#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseFieldController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Tests/PropertiesMicroPolishTests.h"
#include "Tests/PropertiesPolishUiTests.h"
#include "Tests/PropertiesSlotStyleWave2Tests.h"
#include "Tests/PropertiesTilePropsUiTests.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/PropertiesWave4Tests.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/BrowseFieldDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Utils/DragDropUtils.h"
#include "Utils/StackFormat.h"
#include <array>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::UI;
using namespace MapEditor::UI::Properties;
using PropertiesUiTestSupport::MockDocumentSession;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using PropertiesUiTestSupport::sendKey;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

void testConfirmationDialogThreeButtonAndSafeEsc() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

  ConfirmationDialog dlg;
  dlg.show("Invalid Teleport Destination",
           "This teleport leads nowhere, or to a blocking tile.",
           "Save Anyway", false, "Change Destination");
  require(dlg.getConfirmLabel() == "Save Anyway" &&
              dlg.getCancelLabel() == "Change Destination" &&
              dlg.getExtraActionLabel().empty(),
          "ConfirmationDialog must store custom confirm/cancel labels");

  ConfirmationDialog::Result res = ConfirmationDialog::Result::None;
  runImGuiFrame([&]() { res = dlg.render(); });
  require(res == ConfirmationDialog::Result::None && dlg.isOpen(),
          "ConfirmationDialog must open on first rendered frame");

  sendKey(ImGuiKey_Escape, true);
  runImGuiFrame([&]() { res = dlg.render(); });
  sendKey(ImGuiKey_Escape, false);
  require(res == ConfirmationDialog::Result::Cancelled && !dlg.isOpen(),
          "Esc in ConfirmationDialog must return safe Result::Cancelled");

  // 3-button Pattern A: [Save Anyway] [Go To Conflict] [Cancel]
  dlg.show("Duplicate Unique ID", "Unique ID 5000 is already used at (2, 2, 7).",
           "Save Anyway", false, "Cancel", "Go To Conflict");
  require(dlg.getExtraActionLabel() == "Go To Conflict",
          "ConfirmationDialog must store extra action label");
  runImGuiFrame([&]() { res = dlg.render(); });
  require(dlg.isOpen() && res == ConfirmationDialog::Result::None,
          "3-button ConfirmationDialog must open cleanly");

  auto tapNav = [&](ImGuiKey key) {
    sendKey(key, true);
    runImGuiFrame([&]() { res = dlg.render(); });
    sendKey(key, false);
    runImGuiFrame([&]() { res = dlg.render(); });
  };
  tapNav(ImGuiKey_Tab);
  tapNav(ImGuiKey_Tab);
  sendKey(ImGuiKey_Space, true);
  runImGuiFrame([&]() { res = dlg.render(); });
  sendKey(ImGuiKey_Space, false);
  require(res == ConfirmationDialog::Result::ExtraAction && !dlg.isOpen(),
          "Middle button must emit Result::ExtraAction and close popup");

  dlg.show("Drain Test", "Message", "OK");
  runImGuiFrame([&]() { (void)dlg.render(); });
  dlg.reset();
  runImGuiFrame([&]() { res = dlg.render(); });
  require(!dlg.isOpen() && res == ConfirmationDialog::Result::None,
          "reset() must drain popup cleanly");
}

void testEntityPropertiesItemCreatureSpawnAndAba() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = 4, .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
  MockDocumentSession doc(map, &fx.cd);

  const Position pos{4, 4, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(fx.makeItem(100));
  tile->addItem(fx.makeItem(2597));
  const uint64_t letter_id = tile->getItem(0)->getInstanceId();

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

  require(openTarget({PropertyTargetKind::Item, pos, letter_id}) &&
              ctrl.isOpen() && win.isOpen(),
          "openForTarget must open non-modal EntityPropertiesWindow");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });

  // Hard error blocks commit (AID 50 invalid)
  ctrl.getItemEditMutable().action_id = 50;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(ctrl.isOpen() && ctrl.getValidation().hasErrors() &&
              tile->getItem(0)->getActionId() == 0,
          "Invalid AID must block commit and populate validation banner");

  // Valid commit + undo/redo
  ctrl.getItemEditMutable().action_id = 1234;
  ctrl.getItemEditMutable().text = "Hello Tibia";
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(0)->getActionId() == 1234 &&
              tile->getItem(0)->getText() == "Hello Tibia" && doc.canUndo(),
          "Valid item edit must commit and close window");
  require(!doc.undo().empty() && tile->getItem(0)->getActionId() == 0,
          "Undo must restore item properties");
  require(!doc.redo().empty() && tile->getItem(0)->getActionId() == 1234,
          "Redo must reapply item properties");

  // ABA + map_mutation_epoch_ auto-close
  require(openTarget({PropertyTargetKind::Item, pos, tile->getItem(0)->getInstanceId()}),
          "Re-open item must succeed");
  tile->removeItem(0);
  tile->addItem(fx.makeItem(2597));
  doc.bumpEpoch();
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  require(!ctrl.isOpen() && !win.isOpen(),
          "ABA replacement + epoch bump must auto-close EntityPropertiesWindow");

  // Creature edit + undo
  tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  require(openTarget({PropertyTargetKind::Creature, pos,
                      tile->getCreature()->getInstanceId()}),
          "Open creature properties must succeed");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.getCreatureEditMutable().spawn_time = 180;
  ctrl.getCreatureEditMutable().direction = 1;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getCreature()->spawn_time == 180 &&
              tile->getCreature()->direction == 1,
          "Creature edit must commit spawn_time and direction");
  require(!doc.undo().empty() && tile->getCreature()->spawn_time == 60,
          "Undo must restore creature properties");

  // Spawn edit + cancelIfSession
  tile->setSpawn(std::make_unique<Spawn>(pos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));
  require(openTarget({PropertyTargetKind::Spawn, pos, tile->getSpawn()->getInstanceId()}),
          "Open spawn properties must succeed");
  ctrl.cancelIfSession(99, &win, &confirm);
  require(ctrl.isOpen(), "cancelIfSession must ignore mismatched session ID");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.getSpawnEditMutable().radius = 6;
  ctrl.getSpawnEditMutable().npc_radius = 4;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getSpawn()->radius == 6 &&
              tile->getSpawn()->npc_radius == 4,
          "Spawn edit must commit radius and split npc_radius");
  require(!doc.undo().empty() && tile->getSpawn()->radius == 3 &&
              tile->getSpawn()->npc_radius == 2,
          "Undo must restore spawn properties");
}

void testFe5TibiaContainerStackRollbackAndAtomicCommit() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos{6, 6, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(fx.makeItem(100));

  auto root_bp = fx.makeItem(1988);
  Item *bp_ptr = root_bp.get();
  tile->addItem(std::move(root_bp));
  auto bag = fx.makeItem(1987);
  Item *bag_ptr = bag.get();
  tile->addContainerItem(*bp_ptr, std::move(bag));
  tile->addContainerItem(*bag_ptr, fx.makeItem(2148, 10));
  tile->addContainerItem(*bp_ptr, fx.makeItem(2376));

  const uint64_t orig_bp_id = bp_ptr->getInstanceId();
  const uint64_t orig_bag_id = bag_ptr->getInstanceId();
  const uint64_t orig_coin_id = bag_ptr->getContainerItems()[0]->getInstanceId();
  const uint64_t orig_sword_id = bp_ptr->getContainerItems()[1]->getInstanceId();

  EntityPropertiesWindow win;
  ConfirmationDialog confirm;
  UI::Dialogs::FindItemDialog find_dlg;
  EntityPropertiesController ctrl;

  auto openBp = [&]() {
    require(ctrl.openForTarget({PropertyTargetKind::Item, pos, orig_bp_id},
                               {.window = &win, .confirm_dialog = &confirm,
                                .find_item_dialog = &find_dlg, .map = &map,
                                .client_data = &fx.cd, .brushes = &fx.brushes,
                                .session_id = 20,
                                .map_mutation_epoch = doc.getMapMutationEpoch(),
                                .show_notifications = false}),
            "Opening container properties must succeed");
  };
  auto procCtx = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win, .confirm_dialog = &confirm, .find_item_dialog = &find_dlg,
        .document = &doc, .history = &doc, .client_data = &fx.cd,
        .brushes = &fx.brushes, .active_session_id = 20, .show_notifications = false};
  };

  auto runWorkflow = [&]() {
    require(ctrl.getContainerSession().isOpen() &&
                ctrl.getContainerSession().getOpenContainers() ==
                    std::vector<ContainerPath>({{}, {0u}}),
            "Root backpack must auto-expand nested Bag on open");
    runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });

    // Close auto-expanded Bag, then re-open -> stacks below root & selects in left column
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::CloseContainerPanel, 1, 0}},
        procCtx());
    require(ctrl.getContainerSession().getOpenContainers().size() == 1u,
            "Closing auto-expanded nested Bag must remove its panel");
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::OpenContainerSlot, 0, 0}},
        procCtx());
    require(ctrl.getContainerSession().getOpenContainers().size() == 2u &&
                ctrl.getContainerSession().getOpenContainers()[1] == ContainerPath{0u} &&
                ctrl.getContainerSession().getActiveItemPath() == ContainerPath{0u} &&
                ctrl.getActiveItemSubtitle() == "Inside: Backpack (Slot 1)",
            "Re-opening nested Bag must stack panel below root and show nested subtitle");
    runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });

    // Select & edit Gold Coin inside nested Bag
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::SelectSlot, 1, 0}}, procCtx());
    require(ctrl.getContainerSession().getActiveItemPath() == ContainerPath{0u, 0u} &&
                ctrl.getActiveItemSubtitle() == "Inside: Bag (Slot 1)",
            "Selecting nested child must update path and subtitle");
    ctrl.getItemEditMutable().action_id = 3333;
    ctrl.getItemEditMutable().count = 55;

    // Cross-container drag-drop: Sword from root slot 1 -> Bag slot 1
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::MoveSlot, 1, 1, 0, 1}},
        procCtx());
    const Item *w_bag = ctrl.getContainerSession().getItemAt(ContainerPath{0u});
    require(w_bag && w_bag->getContainerItems().size() == 2u &&
                w_bag->getContainerItems()[0]->getActionId() == 3333 &&
                w_bag->getContainerItems()[0]->getCount() == 55 &&
                w_bag->getContainerItems()[1]->getInstanceId() == orig_sword_id,
            "MoveSlot must flush active edit and preserve original_instance_id");

    // Exclusive FindItemDialog ConfirmOnly picker
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::AddAtSlot, 0, 1}}, procCtx());
    require(ctrl.ownsFindItemPicker() && find_dlg.isOpen(),
            "AddAtSlot must claim exclusive FindItemDialog picker ownership");
    find_dlg.close();
    const UI::Dialogs::FindItemDialogResult pick_res =
        UI::Dialogs::ConfirmItemAction{.is_creature = false, .server_id = 2376,
                                       .display_name = "Sword"};
    require(ctrl.handleFindItemResult(pick_res, &fx.cd, &map, &fx.brushes, false) &&
                !ctrl.ownsFindItemPicker() &&
                ctrl.getContainerSession().getWorkingRoot()->getContainerItems().size() == 2u,
            "handleFindItemResult must add item and release picker ownership");
  };

  // Pass 1: Cancel -> ZERO map mutation & ZERO undo entries
  openBp();
  runWorkflow();
  ctrl.handleWindowAction({.cancel_requested = true}, procCtx());
  require(!ctrl.isOpen() && !doc.canUndo() &&
              bp_ptr->getContainerItems().size() == 2u &&
              bag_ptr->getContainerItems().size() == 1u &&
              bag_ptr->getContainerItems()[0]->getActionId() == 0 &&
              bag_ptr->getContainerItems()[0]->getCount() == 10,
          "Cancel must roll back container session with zero map mutation");

  // Pass 2: OK -> 1 atomic undo entry preserving original_instance_id
  openBp();
  runWorkflow();
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && doc.canUndo(), "OK must commit container session");

  const Item *live_bp = tile->getItem(0);
  const Item *live_bag = live_bp->getContainerItems()[0].get();
  const Item *added_sword = live_bp->getContainerItems()[1].get();
  require(live_bp->getInstanceId() == orig_bp_id &&
              live_bag->getInstanceId() == orig_bag_id &&
              live_bag->getContainerItems().size() == 2u &&
              live_bag->getContainerItems()[0]->getInstanceId() == orig_coin_id &&
              live_bag->getContainerItems()[0]->getActionId() == 3333 &&
              live_bag->getContainerItems()[0]->getCount() == 55 &&
              live_bag->getContainerItems()[1]->getInstanceId() == orig_sword_id &&
              added_sword->getServerId() == 2376 &&
              added_sword->getInstanceId() != 0u &&
              added_sword->getInstanceId() != orig_sword_id,
          "Atomic commit must preserve original_instance_id and mint ID for new item");

  require(!doc.undo().empty() && !doc.canUndo() &&
              tile->getItem(0)->getContainerItems()[0]->getContainerItems().size() == 1u &&
              tile->getItem(0)->getContainerItems()[0]->getContainerItems()[0]->getActionId() == 0,
          "Single Undo must revert all FE-5 container edits");
}

void testFe3TeleportEyedropperAndSafeEscWarning() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position tp_pos{5, 5, 7};
  const Position walkable_dest{8, 8, 7};
  const Position void_dest{12, 12, 7};
  Tile *tp_tile = map.getOrCreateTile(tp_pos);
  tp_tile->setGround(fx.makeItem(100));
  tp_tile->addItem(fx.makeItem(1387));
  map.getOrCreateTile(walkable_dest)->setGround(fx.makeItem(100));

  EntityPropertiesWindow win;
  ConfirmationDialog confirm;
  EntityPropertiesController ctrl;
  std::optional<Position> jumped_to;

  auto procCtx = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win, .confirm_dialog = &confirm, .document = &doc,
        .history = &doc, .client_data = &fx.cd, .brushes = &fx.brushes,
        .active_session_id = 30,
        .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
        .show_notifications = false};
  };

  require(ctrl.openForTarget({PropertyTargetKind::Item, tp_pos,
                              tp_tile->getItem(0)->getInstanceId()},
                             {.window = &win, .confirm_dialog = &confirm, .map = &map,
                              .client_data = &fx.cd, .session_id = 30,
                              .map_mutation_epoch = doc.getMapMutationEpoch(),
                              .show_notifications = false}),
          "Open teleport properties must succeed");

  ctrl.handleWindowAction({.pick_teleport_on_map = true}, procCtx());
  require(ctrl.isPickingTeleportDestination(), "Eyedropper must activate");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });

  sendKey(ImGuiKey_Escape, true);
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  sendKey(ImGuiKey_Escape, false);
  require(!ctrl.isPickingTeleportDestination() && ctrl.isOpen() && win.isOpen(),
          "Esc during teleport picking must cancel picking while keeping window open");

  ctrl.handleWindowAction({.pick_teleport_on_map = true}, procCtx());
  require(ctrl.handleTeleportPickClick(void_dest, &map) &&
              !ctrl.isPickingTeleportDestination() &&
              ctrl.getItemEdit().teleport_dest == void_dest,
          "handleTeleportPickClick must fill destination and exit pick mode");

  ctrl.handleWindowAction({.go_to_teleport = true}, procCtx());
  require(jumped_to == void_dest && ctrl.isOpen(),
          "Go To teleport must invoke callback while keeping window open");

  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  require(confirm.isOpen() && confirm.getConfirmLabel() == "Save Anyway" &&
              confirm.getCancelLabel() == "Change Destination",
          "Void teleport destination must trigger InvalidTeleportDest warning");

  sendKey(ImGuiKey_Escape, true);
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  sendKey(ImGuiKey_Escape, false);
  require(!confirm.isOpen() && ctrl.isOpen() &&
              tp_tile->getItem(0)->getTeleportDestination() == nullptr,
          "Safe Esc on InvalidTeleportDest must NOT save");

  ctrl.handleWindowAction({.pick_teleport_on_map = true}, procCtx());
  require(ctrl.handleTeleportPickClick(walkable_dest, &map),
          "Picking walkable tile must succeed");
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tp_tile->getItem(0)->getTeleportDestination() &&
              *tp_tile->getItem(0)->getTeleportDestination() == walkable_dest,
          "Walkable teleport destination must commit cleanly");
}

void testBe1UidConflictAndGoToConflict() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos_a{2, 2, 7};
  const Position pos_b{9, 9, 7};
  Tile *tile_a = map.getOrCreateTile(pos_a);
  tile_a->setGround(fx.makeItem(100));
  auto item_a = fx.makeItem(2376);
  item_a->setUniqueId(5555);
  tile_a->addItem(std::move(item_a));

  Tile *tile_b = map.getOrCreateTile(pos_b);
  tile_b->setGround(fx.makeItem(100));
  tile_b->addItem(fx.makeItem(2376));

  PropertyUniquenessIndex uid_index;
  uid_index.rebuild(map);
  doc.setUniquenessIndex(&uid_index);

  EntityPropertiesWindow win;
  ConfirmationDialog confirm;
  EntityPropertiesController ctrl;
  std::optional<Position> jumped_to;

  auto procCtx = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win, .confirm_dialog = &confirm, .document = &doc,
        .history = &doc, .client_data = &fx.cd, .brushes = &fx.brushes,
        .uniqueness_index = &uid_index, .active_session_id = 40,
        .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
        .show_notifications = false};
  };

  require(ctrl.openForTarget({PropertyTargetKind::Item, pos_b,
                              tile_b->getItem(0)->getInstanceId()},
                             {.window = &win, .confirm_dialog = &confirm, .map = &map,
                              .client_data = &fx.cd, .uniqueness_index = &uid_index,
                              .session_id = 40,
                              .map_mutation_epoch = doc.getMapMutationEpoch(),
                              .show_notifications = false}),
          "Open item B must succeed");

  ctrl.getItemEditMutable().unique_id = 5555;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  require(confirm.isOpen() && confirm.getConfirmLabel() == "Save Anyway" &&
              confirm.getExtraActionLabel() == "Go To Conflict" &&
              confirm.getCancelLabel() == "Cancel",
          "BE-1 UID conflict must offer [Save Anyway] [Go To Conflict] [Cancel]");

  auto tapNav = [&](ImGuiKey key) {
    sendKey(key, true);
    runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
    sendKey(key, false);
    runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  };
  tapNav(ImGuiKey_Tab);
  tapNav(ImGuiKey_Tab);
  sendKey(ImGuiKey_Space, true);
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  sendKey(ImGuiKey_Space, false);

  require(!confirm.isOpen() && jumped_to == pos_a && ctrl.isOpen() &&
              win.isOpen() && tile_b->getItem(0)->getUniqueId() == 0,
          "Go To Conflict must jump to pos_a while keeping EntityPropertiesWindow open");

  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  require(confirm.isOpen(), "Second commit must re-open UID conflict warning");
  // Popup remembers previous NavId (middle button "Go To Conflict"); Left moves to "Save Anyway"
  tapNav(ImGuiKey_LeftArrow);
  sendKey(ImGuiKey_Space, true);
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  sendKey(ImGuiKey_Space, false);
  require(!confirm.isOpen() && !ctrl.isOpen() &&
              tile_b->getItem(0)->getUniqueId() == 5555 &&
              uid_index.countOccurrences(5555) == 2u,
          "Save Anyway must commit duplicate UID and update index");
}

void testBrowseFieldDialogAndController() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos{7, 7, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(fx.makeItem(100));
  tile->addItem(fx.makeItem(1650)); // Chair
  tile->addItem(fx.makeItem(1209)); // Closed Door
  tile->addItem(fx.makeItem(2376)); // Sword

  const uint64_t chair_id = tile->getItem(0)->getInstanceId();
  const uint64_t door_id = tile->getItem(1)->getInstanceId();
  const uint64_t sword_id = tile->getItem(2)->getInstanceId();

  BrowseFieldDialog dlg;
  BrowseFieldController ctrl;
  std::optional<PropertyTarget> opened_props;
  uint16_t selected_raw_sid = 0;

  auto procCtx = [&]() {
    return BrowseFieldController::ProcessContext{
        .dialog = &dlg, .document = &doc, .history = &doc,
        .client_data = &fx.cd, .brushes = &fx.brushes, .active_session_id = 50,
        .on_open_properties = [&](const PropertyTarget &t) { opened_props = t; },
        .on_select_raw = [&](uint16_t sid) { selected_raw_sid = sid; },
        .show_notifications = false};
  };

  require(ctrl.openForTile(pos, {&dlg, &map, 50, sword_id}),
          "openForTile must open BrowseFieldDialog");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  require(ctrl.isOpen() && dlg.isOpen() && dlg.getSelectedInstanceId() == sword_id,
          "BrowseFieldDialog must render rows and keep selection");

  require(ctrl.handleAction(TileStackAction{TileStackActionKind::MoveUp, sword_id, 2, false, 2376},
                            procCtx()) &&
              tile->getItem(1)->getInstanceId() == sword_id,
          "MoveUp must swap stack order");
  require(ctrl.handleAction(TileStackAction{TileStackActionKind::Rotate, chair_id, 0, false, 1650},
                            procCtx()) &&
              tile->getItem(0)->getServerId() == 1651,
          "Rotate must rotate chair");
  require(ctrl.handleAction(TileStackAction{TileStackActionKind::SwitchDoor, door_id, 2, false, 1209},
                            procCtx()) &&
              tile->getItem(2)->getServerId() == 1210,
          "SwitchDoor must toggle door");
  require(ctrl.handleAction(TileStackAction{TileStackActionKind::SelectRaw, sword_id, 1, false, 2376},
                            procCtx()) &&
              selected_raw_sid == 2376,
          "SelectRaw must invoke callback");
  require(ctrl.handleAction(TileStackAction{TileStackActionKind::OpenProperties, sword_id, 1, false, 2376},
                            procCtx()) &&
              opened_props && opened_props->instance_id == sword_id,
          "OpenProperties must emit target");
  require(ctrl.handleAction(TileStackAction{TileStackActionKind::Delete, sword_id, 1, false, 2376},
                            procCtx()) &&
              tile->getItemCount() == 2u,
          "Delete must remove item");
  require(!doc.undo().empty() && tile->getItemCount() == 3u,
          "Undo must restore deleted item");
  require(ctrl.handleAction(BrowseFieldCloseAction{}, procCtx()) &&
              !ctrl.isOpen() && !dlg.isOpen(),
          "BrowseFieldCloseAction must close dialog");
  require(ctrl.openForTile(pos, {&dlg, &map, 50, sword_id}),
          "reopen BrowseFieldDialog for session cancel check");

  ctrl.cancelIfSession(99, &dlg);
  require(ctrl.isOpen(), "cancelIfSession must ignore mismatched session");
  ctrl.cancelIfSession(50, &dlg);
  require(!ctrl.isOpen() && !dlg.isOpen(), "cancelIfSession must close dialog");
}

void testMapPropertiesDialogAndController() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));

  // New unsaved OTBM map (empty filename!)
  ChunkedMap otbm_map;
  otbm_map.createNew(64, 64, 1098);
  otbm_map.setDescriptions({"Primary desc", "Extra OTBM metadata"});
  otbm_map.setHouseFile("old-house.xml");
  MockDocumentSession doc(otbm_map);

  MapPropertiesDialog dlg;
  MapPropertiesController ctrl;
  require(ctrl.open({&dlg, &otbm_map, nullptr, 7}) && ctrl.isOpen() &&
              dlg.isOpen() && dlg.isSupported(),
          "Unsaved OTBM map must open MapPropertiesDialog in supported mode");

  auto procCtx = [&](uint64_t sid = 7) {
    return MapPropertiesController::ProcessContext{
        &dlg, &doc, &doc, sid, false};
  };

  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  dlg.getEditMutable().description = "Updated description";
  dlg.getEditMutable().house_file = "new-house.xml";
  dlg.getEditMutable().waypoint_file = "new-wp.xml";

  sendKey(ImGuiKey_Enter, true);
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  sendKey(ImGuiKey_Enter, false);

  require(!ctrl.isOpen() && !dlg.isOpen() && doc.isModified() && doc.canUndo() &&
              otbm_map.getDescriptions().size() == 2u &&
              otbm_map.getDescriptions()[0] == "Updated description" &&
              otbm_map.getDescriptions()[1] == "Extra OTBM metadata" &&
              otbm_map.getHouseFile() == "new-house.xml" &&
              otbm_map.getWaypointFile() == "new-wp.xml",
          "MapPropertiesController must commit via MapPropertiesDelta preserving descriptions_[1..N]");
  require(!doc.undo().empty() &&
              otbm_map.getDescriptions()[0] == "Primary desc" &&
              otbm_map.getHouseFile() == "old-house.xml",
          "Undo MapPropertiesDelta must restore previous metadata");

  // SEC map -> unsupported
  ChunkedMap sec_map;
  sec_map.createNew(64, 64, 770);
  sec_map.setFormatProfile(MapFormatProfile{.container_format = MapContainerFormat::Sec});
  MockDocumentSession sec_doc(sec_map);
  require(ctrl.open({&dlg, &sec_map, nullptr, 8}) && !dlg.isSupported(),
          "SEC map must open in unsupported mode");
  runImGuiFrame([&]() { ctrl.processFrame({&dlg, &sec_doc, &sec_doc, 8, false}); });

  ctrl.cancelIfSession(99, &dlg);
  require(ctrl.isOpen(), "cancelIfSession must ignore mismatched session");
  ctrl.cancelIfSession(8, &dlg);
  require(!ctrl.isOpen() && !dlg.isOpen(), "cancelIfSession must cancel matching session");
}

void testStackFormatAndTypedDragDropHelpers() {
  // StackFormat: normal formatting, null-termination, and truncation bounds
  std::array<char, 16> buf{};
  const std::string_view full =
      MapEditor::Utils::formatToStack(buf, "ID: {}", 12345);
  require(full == "ID: 12345" && buf[full.size()] == '\0',
          "formatToStack must null-terminate normal output");

  std::array<char, 6> tiny{};
  const std::string_view trunc =
      MapEditor::Utils::formatToStack(tiny, "ABCDEFGHIJK");
  require(trunc == "ABCDE" && tiny[5] == '\0',
          "formatToStack must truncate cleanly at N-1 with null terminator");

  // DragDropUtils: rejects mismatched payload sizes safely
  struct SmallPayload { uint32_t a = 0; };
  struct BigPayload { uint64_t a = 0; uint64_t b = 0; };
  ScopedHeadlessImGui imgui(ImVec2(640.0f, 480.0f));
  runImGuiFrame([&]() {
    ImGuiContext *g = ImGui::GetCurrentContext();
    const SmallPayload src{42u};
    ImGui::SetDragDropPayload("TEST_TYPED_DD", &src, sizeof(src));
    g->DragDropActive = true;
    require(UI::Utils::getActiveTypedPayload<SmallPayload>("TEST_TYPED_DD") != nullptr &&
                UI::Utils::getActiveTypedPayload<SmallPayload>("TEST_TYPED_DD")->a == 42u,
            "getActiveTypedPayload must return data when type and size match");
    require(UI::Utils::getActiveTypedPayload<BigPayload>("TEST_TYPED_DD") == nullptr,
            "getActiveTypedPayload must reject payload when sizeof(T) mismatches");
    g->DragDropActive = false;
  });
}

} // namespace

int main() {
  try {
    testStackFormatAndTypedDragDropHelpers();
    std::cout << "[PASS] StackFormat & typed DragDropUtils helpers\n";
    testConfirmationDialogThreeButtonAndSafeEsc();
    std::cout << "[PASS] ConfirmationDialog 3-button Pattern A & safe Esc\n";
    testEntityPropertiesItemCreatureSpawnAndAba();
    std::cout << "[PASS] EntityPropertiesWindow + Controller (Item/Creature/Spawn/ABA)\n";
    testFe5TibiaContainerStackRollbackAndAtomicCommit();
    std::cout << "[PASS] FE-5 Tibia Backpack-Stack rollback & atomic commit\n";
    testFe3TeleportEyedropperAndSafeEscWarning();
    std::cout << "[PASS] FE-3 Teleport Eyedropper & safe-Esc InvalidTeleportDest\n";
    testBe1UidConflictAndGoToConflict();
    std::cout << "[PASS] BE-1 UID Conflict warning & Go To Conflict jump\n";
    testBrowseFieldDialogAndController();
    std::cout << "[PASS] BrowseFieldDialog popup + BrowseFieldController\n";
    testMapPropertiesDialogAndController();
    std::cout << "[PASS] MapPropertiesDialog + MapPropertiesController (OTBM/SEC/Undo)\n";
    PropertiesPolishUiTests::runAll();
    std::cout << "[PASS] UX Polish Round 1 UI (hover-only tooltips, Rotate-to, Count presets, 3-col Podium, Creature 4-dir)\n";
    PropertiesWave4Tests::runAll();
    PropertiesTilePropsUiTests::runAll();
    PropertiesSlotStyleWave2Tests::runAll();
    PropertiesMicroPolishTests::runAll();
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] PropertiesUiControllerTests: " << ex.what() << "\n";
    return 1;
  }
}
