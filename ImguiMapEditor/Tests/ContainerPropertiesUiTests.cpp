#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Widgets/Properties/ContainerGridWidget.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::UI;
using namespace MapEditor::UI::Properties;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::MockDocumentSession;
using PropertiesUiTestSupport::pressKey;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using PropertiesUiTestSupport::tapPopupButton;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

void testControllerPickupableEnforcement() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  UI::Dialogs::FindItemDialog find_dlg;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);
  const Position c_pos{10, 10, 7};
  Tile *c_tile = map.getOrCreateTile(c_pos);
  c_tile->setGround(fx.makeItem(100));
  c_tile->addItem(fx.makeItem(1988));
  const uint64_t bp_id = c_tile->getItem(0)->getInstanceId();

  EntityPropertiesWindow ep_win;
  EntityPropertiesController ep_ctrl;
  auto epProc = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &ep_win,
        .find_item_dialog = &find_dlg, .document = &doc, .history = &doc,
        .client_data = &fx.cd, .brushes = &fx.brushes,
        .active_session_id = 96, .show_notifications = false};
  };

  require(ep_ctrl.openForTarget(
              {PropertyTargetKind::Item, c_pos, bp_id},
              {.window = &ep_win,
               .find_item_dialog = &find_dlg, .map = &map,
               .client_data = &fx.cd, .brushes = &fx.brushes, .session_id = 96,
               .map_mutation_epoch = doc.getMapMutationEpoch(),
               .show_notifications = false}),
          "open container in EntityPropertiesController");
  Services::Search::ItemCatalogService catalog;
  auto checkOnlyPickupablesOpen = [&]() {
    runImGuiFrame([&]() {
      (void)find_dlg.render({.client_data = &fx.cd,
                             .brush_registry = &fx.brushes,
                             .catalog_service = &catalog});
    });
    return find_dlg.isOpen() && !find_dlg.filteredIndices().empty() &&
           std::ranges::all_of(find_dlg.filteredIndices(), [&](size_t idx) {
             const auto &e = catalog.entries()[idx];
             const ItemType *it = fx.cd.getItemTypeByServerId(e.server_id);
             return !e.is_creature && it && it->isPickupable();
           });
  };

  ep_ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::AddAtSlot, 0, 0}},
      epProc());
  require(checkOnlyPickupablesOpen() &&
              findWindowContaining("Add Item to Container") != nullptr,
          "modal container AddAtSlot opens FindItemDialog with only_pickupables=true");
  find_dlg.close();

  require(ep_ctrl.handleFindItemResult(
              UI::Dialogs::ConfirmItemAction{.is_creature = false,
                                             .server_id = 1387,
                                             .display_name = "magic forcefield"},
              epProc()) &&
              ep_ctrl.getContainerSession()
                  .getWorkingRoot()
                  ->getContainerItems()
                  .empty(),
          "EntityPropertiesController rejects non-pickupable item in modal container");

  ep_ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::AddAtSlot, 0, 0}},
      epProc());
  find_dlg.close();
  require(ep_ctrl.handleFindItemResult(
              UI::Dialogs::ConfirmItemAction{.is_creature = false,
                                             .server_id = 2376,
                                             .display_name = "Sword"},
              epProc()) &&
              ep_ctrl.getContainerSession()
                      .getWorkingRoot()
                      ->getContainerItems()
                      .size() == 1u,
          "EntityPropertiesController accepts pickupable item in modal container");
  ep_ctrl.cancel(&ep_win, &find_dlg);

  ep_ctrl.requestDirectContainerItemPick(
      {.session_id = 96, .pos = c_pos, .container_instance_id = bp_id},
      &find_dlg);
  require(checkOnlyPickupablesOpen(),
          "direct container pick sets only_pickupables=true");
  find_dlg.close();
  require(ep_ctrl.handleFindItemResult(
              UI::Dialogs::ConfirmItemAction{.is_creature = false,
                                             .server_id = 1387,
                                             .display_name = "magic forcefield"},
              epProc()) &&
              c_tile->getItem(0)->getContainerItems().empty(),
          "direct container pick rejects non-pickupable item cleanly");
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
  const uint64_t orig_coin_id =
      bag_ptr->getContainerItems()[0]->getInstanceId();
  const uint64_t orig_sword_id =
      bp_ptr->getContainerItems()[1]->getInstanceId();

  EntityPropertiesWindow win;
  UI::Dialogs::FindItemDialog find_dlg;
  EntityPropertiesController ctrl;

  auto openBp = [&]() {
    require(ctrl.openForTarget({PropertyTargetKind::Item, pos, orig_bp_id},
                               {.window = &win,
                                .find_item_dialog = &find_dlg, .map = &map,
                                .client_data = &fx.cd, .brushes = &fx.brushes,
                                .session_id = 20,
                                .map_mutation_epoch = doc.getMapMutationEpoch(),
                                .show_notifications = false}),
            "Opening container properties must succeed");
  };
  auto procCtx = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win, .find_item_dialog = &find_dlg,
        .document = &doc, .history = &doc, .client_data = &fx.cd,
        .brushes = &fx.brushes, .active_session_id = 20,
        .show_notifications = false};
  };

  auto runWorkflow = [&]() {
    require(ctrl.getContainerSession().isOpen() &&
                ctrl.getContainerSession().getOpenContainers() ==
                    std::vector<ContainerPath>({{}, {0u}}),
            "Root backpack must auto-expand nested Bag on open");
    runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });

    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::CloseContainerPanel, 1, 0}},
        procCtx());
    require(ctrl.getContainerSession().getOpenContainers().size() == 1u,
            "Closing auto-expanded nested Bag must remove its panel");
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::OpenContainerSlot, 0, 0}},
        procCtx());
    require(ctrl.getContainerSession().getOpenContainers().size() == 2u &&
                ctrl.getContainerSession().getOpenContainers()[1] ==
                    ContainerPath{0u} &&
                ctrl.getContainerSession().getActiveItemPath() ==
                    ContainerPath{0u} &&
                ctrl.getActiveItemSubtitle() == "Inside: Backpack (Slot 1)",
            "Re-opening nested Bag must stack panel below root and show nested subtitle");
    runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });

    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::SelectSlot, 1, 0}},
        procCtx());
    require(ctrl.getContainerSession().getActiveItemPath() ==
                ContainerPath{0u, 0u} &&
                ctrl.getActiveItemSubtitle() == "Inside: Bag (Slot 1)",
            "Selecting nested child must update path and subtitle");
    ctrl.getItemEditMutable().action_id = 3333;
    ctrl.getItemEditMutable().count = 55;

    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::MoveSlot, 1, 1, 0, 1}},
        procCtx());
    const Item *w_bag = ctrl.getContainerSession().getItemAt(ContainerPath{0u});
    require(w_bag && w_bag->getContainerItems().size() == 2u &&
                w_bag->getContainerItems()[0]->getActionId() == 3333 &&
                w_bag->getContainerItems()[0]->getCount() == 55 &&
                w_bag->getContainerItems()[1]->getInstanceId() == orig_sword_id,
            "MoveSlot must flush active edit and preserve original_instance_id");

    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::AddAtSlot, 0, 1}},
        procCtx());
    require(ctrl.ownsFindItemPicker() && find_dlg.isOpen(),
            "AddAtSlot must claim exclusive FindItemDialog picker ownership");
    find_dlg.close();
    const UI::Dialogs::FindItemDialogResult pick_res =
        UI::Dialogs::ConfirmItemAction{
            .is_creature = false, .server_id = 2376, .display_name = "Sword"};
    require(ctrl.handleFindItemResult(pick_res, procCtx()) &&
                !ctrl.ownsFindItemPicker() &&
                ctrl.getContainerSession()
                        .getWorkingRoot()
                        ->getContainerItems()
                        .size() == 2u,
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
              live_bag->getContainerItems()[0]->getInstanceId() ==
                  orig_coin_id &&
              live_bag->getContainerItems()[0]->getActionId() == 3333 &&
              live_bag->getContainerItems()[0]->getCount() == 55 &&
              live_bag->getContainerItems()[1]->getInstanceId() ==
                  orig_sword_id &&
              added_sword->getServerId() == 2376 &&
              added_sword->getInstanceId() != 0u &&
              added_sword->getInstanceId() != orig_sword_id,
          "Atomic commit must preserve original_instance_id and mint ID for new item");
  require(!doc.undo().empty() && !doc.canUndo() &&
              tile->getItem(0)->getContainerItems()[0]->getContainerItems().size() == 1u &&
              tile->getItem(0)->getContainerItems()[0]->getContainerItems()[0]
                      ->getActionId() == 0,
          "Single Undo must revert all FE-5 container edits");
}

void testFe5FlushReopenAndInContainerTeleport() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos{5, 5, 7}, dest{8, 8, 7};
  map.getOrCreateTile(dest)->setGround(fx.makeItem(100));
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(fx.makeItem(100));

  auto bp = fx.makeItem(1988);
  Item *bp_ptr = bp.get();
  tile->addItem(std::move(bp));
  auto bag = fx.makeItem(1987);
  Item *bag_ptr = bag.get();
  tile->addContainerItem(*bp_ptr, std::move(bag));
  tile->addContainerItem(*bag_ptr, fx.makeItem(2148, 5)); // coin inside bag
  tile->addContainerItem(*bp_ptr, fx.makeItem(1387));     // teleport root slot 1
  tile->addContainerItem(*bp_ptr, fx.makeItem(2376));     // sword root slot 2

  EntityPropertiesWindow win;
  UI::Dialogs::FindItemDialog find_dlg;
  EntityPropertiesController ctrl;
  auto procCtx = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win,
        .find_item_dialog = &find_dlg, .document = &doc, .history = &doc,
        .client_data = &fx.cd, .brushes = &fx.brushes, .active_session_id = 88,
        .show_notifications = false};
  };
  require(ctrl.openForTarget({PropertyTargetKind::Item, pos,
                              bp_ptr->getInstanceId()},
                             {.window = &win,
                              .find_item_dialog = &find_dlg, .map = &map,
                              .client_data = &fx.cd, .brushes = &fx.brushes,
                              .session_id = 88,
                              .map_mutation_epoch = doc.getMapMutationEpoch(),
                              .show_notifications = false}),
          "open container");

  // CloseContainerPanel flushes unsaved nested child edit
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::OpenContainerSlot, 0, 0}},
      procCtx());
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::SelectSlot, 1, 0}},
      procCtx());
  ctrl.getItemEditMutable().action_id = 4444;
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::CloseContainerPanel, 1, 0}},
      procCtx());
  const Item *w_bag = ctrl.getContainerSession().getItemAt(ContainerPath{0u});
  require(ctrl.getContainerSession().getActiveItemPath() == ContainerPath{0u} &&
              w_bag && w_bag->getContainerItems()[0]->getActionId() == 4444u,
          "CloseContainerPanel must flush unsaved nested child edit");

  // OpenContainerSlot on already-active container preserves unsaved item_edit_
  ctrl.getItemEditMutable().action_id = 5555;
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::OpenContainerSlot, 0, 0}},
      procCtx());
  require(ctrl.getContainerSession().getOpenContainers().size() == 2u &&
              ctrl.getItemEdit().action_id == 5555,
          "OpenContainerSlot on already-active container must not overwrite item_edit_");

  // Invalid AID=50 blocks CopyContents, AddAtSlot, and unrelated RemoveSlot
  ctrl.getItemEditMutable().action_id = 50;
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::CopyContents, 0, 0}},
      procCtx());
  require(ctrl.getValidation().hasErrors() &&
              !ctrl.getContainerSession().hasClipboardContents(),
          "invalid edit must block CopyContents");
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::AddAtSlot, 0, 3}},
      procCtx());
  require(!ctrl.ownsFindItemPicker(), "invalid edit must block AddAtSlot");
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::RemoveSlot, 0, 2}},
      procCtx());
  require(ctrl.getContainerSession()
                  .getWorkingRoot()
                  ->getContainerItems()
                  .size() == 3u,
          "invalid edit must block unrelated RemoveSlot");

  // Valid AID survives AddAtSlot + handleFindItemResult
  ctrl.getItemEditMutable().action_id = 6666;
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::AddAtSlot, 0, 3}},
      procCtx());
  require(ctrl.ownsFindItemPicker(), "AddAtSlot opens picker");
  ctrl.getItemEditMutable().action_id = 6667;
  find_dlg.close();
  require(ctrl.handleFindItemResult(
              UI::Dialogs::ConfirmItemAction{.is_creature = false,
                                             .server_id = 2376,
                                             .display_name = "Sword"},
              procCtx()) &&
              ctrl.getItemEdit().action_id == 6667,
          "handleFindItemResult must not clobber unsaved item_edit_");

  // Narrow teleport pick inside container must NOT flush unvalidated action_id=50
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::SelectSlot, 0, 1}},
      procCtx());
  ctrl.getItemEditMutable().action_id = 50;
  ctrl.handleWindowAction({.pick_teleport_on_map = true}, procCtx());
  require(ctrl.isPickingTeleportDestination() &&
              ctrl.handleTeleportPickClick(dest) &&
              !ctrl.isPickingTeleportDestination() &&
              ctrl.getItemEdit().teleport_dest == dest,
          "narrow teleport pick updates teleport_dest");
  const Item *w_tp = ctrl.getContainerSession().getItemAt({1u});
  require(w_tp && w_tp->getTeleportDestination() != nullptr &&
              *w_tp->getTeleportDestination() == dest &&
              w_tp->getActionId() == 0u,
          "handleTeleportPickClick must NOT flush unvalidated action_id=50 into working container");

  // Restore valid AID, edit sword, commit all atomically
  ctrl.getItemEditMutable().action_id = 0;
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::SelectSlot, 0, 2}},
      procCtx());
  ctrl.getItemEditMutable().action_id = 7777;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  const Item *live_bp = tile->getItem(0);
  require(!ctrl.isOpen() &&
              live_bp->getContainerItems()[0]->getActionId() == 6667u &&
              live_bp->getContainerItems()[0]->getContainerItems()[0]
                      ->getActionId() == 4444u &&
              live_bp->getContainerItems()[1]->getTeleportDestination() &&
              *live_bp->getContainerItems()[1]->getTeleportDestination() ==
                  dest &&
              live_bp->getContainerItems()[2]->getActionId() == 7777u,
          "container commit must preserve all nested edits and FE-3 teleport");
}

void testIntraContainerUidSwapAndExternalSyncGuard() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos_a{6, 6, 7}, pos_b{14, 14, 7};
  Tile *t_b = map.getOrCreateTile(pos_b);
  t_b->setGround(fx.makeItem(100));
  auto ext_sword = fx.makeItem(2376);
  ext_sword->setUniqueId(6000);
  t_b->addItem(std::move(ext_sword));

  Tile *t_a = map.getOrCreateTile(pos_a);
  t_a->setGround(fx.makeItem(100));
  auto bp = fx.makeItem(1988);
  Item *bp_ptr = bp.get();
  t_a->addItem(std::move(bp));
  auto ch0 = fx.makeItem(2376);
  ch0->setUniqueId(5000);
  t_a->addContainerItem(*bp_ptr, std::move(ch0));
  auto ch1 = fx.makeItem(2376);
  ch1->setUniqueId(5001);
  t_a->addContainerItem(*bp_ptr, std::move(ch1));
  const uint64_t bp_id = t_a->getItem(0)->getInstanceId();

  PropertyUniquenessIndex uid_index;
  uid_index.rebuild(map);
  doc.setUniquenessIndex(&uid_index);

  Services::UserFeedback::FeedbackService feedback;
  FeedbackModalHost modal_host;
  EntityPropertiesWindow win;
  UI::Dialogs::FindItemDialog find_dlg;
  EntityPropertiesController ctrl;
  std::optional<Position> jumped_to;

  auto epOpen = [&]() {
    return ctrl.openForTarget(
        {PropertyTargetKind::Item, pos_a, bp_id},
        {.window = &win,
         .find_item_dialog = &find_dlg, .map = &map, .client_data = &fx.cd,
         .brushes = &fx.brushes, .uniqueness_index = &uid_index,
         .session_id = 301, .map_mutation_epoch = doc.getMapMutationEpoch(),
         .show_notifications = false, .document = &doc, .history = &doc,
         .feedback = &feedback});
  };
  auto epProc = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win,
        .find_item_dialog = &find_dlg, .document = &doc, .history = &doc,
        .client_data = &fx.cd, .brushes = &fx.brushes,
        .uniqueness_index = &uid_index, .active_session_id = 301,
        .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
        .show_notifications = false, .feedback = &feedback};
  };
  auto step = [&]() {
    runImGuiFrame([&]() {
      ctrl.processFrame(epProc());
      modal_host.render(feedback);
    });
  };
  auto isModalOpenWithTitle = [&](std::string_view title) {
    const auto front = feedback.frontModal();
    return modal_host.isModalOpen() && front != nullptr &&
           front->title == title;
  };

  // Intra-container UID swap (5000 <-> 5001) produces zero warnings
  require(epOpen(), "open bp for UID swap");
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::SelectSlot, 0, 0}},
      epProc());
  ctrl.getItemEditMutable().unique_id = 5001;
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::SelectSlot, 0, 1}},
      epProc());
  ctrl.getItemEditMutable().unique_id = 5000;
  ctrl.handleWindowAction({.commit_requested = true}, epProc());
  const uint64_t ch0_id =
      t_a->getItem(0)->getContainerItems()[0]->getInstanceId();
  const uint64_t ch1_id =
      t_a->getItem(0)->getContainerItems()[1]->getInstanceId();
  require(!feedback.hasPendingModals() && !ctrl.isOpen() &&
              t_a->getItem(0)->getContainerItems()[0]->getUniqueId() == 5001u &&
              t_a->getItem(0)->getContainerItems()[1]->getUniqueId() == 5000u &&
              uid_index.findConflict(5000, pos_b, 0u) == pos_a &&
              !uid_index.findConflict(5000, pos_a, ch1_id).has_value() &&
              uid_index.findConflict(5001, pos_b, 0u) == pos_a &&
              !uid_index.findConflict(5001, pos_a, ch0_id).has_value(),
          "intra-container UID swap must produce zero false-positive warnings");

  // Intra-container UID reuse onto new child -> ZERO warnings
  require(epOpen(), "open bp for UID reuse");
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::SelectSlot, 0, 0}},
      epProc());
  ctrl.getItemEditMutable().unique_id = 0;
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::AddAtSlot, 0, 2}},
      epProc());
  find_dlg.close();
  require(ctrl.handleFindItemResult(
              UI::Dialogs::ConfirmItemAction{.is_creature = false,
                                             .server_id = 2376,
                                             .display_name = "Sword"},
              epProc()),
          "add new child inside backpack");
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::SelectSlot, 0, 2}},
      epProc());
  ctrl.getItemEditMutable().unique_id = 5001;
  ctrl.handleWindowAction({.commit_requested = true}, epProc());
  require(!feedback.hasPendingModals() && !ctrl.isOpen() &&
              t_a->getItem(0)->getContainerItems()[0]->getUniqueId() == 0u &&
              t_a->getItem(0)->getContainerItems()[2]->getUniqueId() == 5001u,
          "intra-container UID reuse onto new child must produce zero warnings");

  // Genuine intra-container duplicate & external conflict STILL warn
  require(epOpen(), "open bp for dup check");
  ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::SelectSlot, 0, 0}},
      epProc());
  ctrl.getItemEditMutable().unique_id = 5000;
  ctrl.handleWindowAction({.commit_requested = true}, epProc());
  step();
  require(isModalOpenWithTitle("Duplicate Unique ID"),
          "genuine intra-container duplicate UID must still warn");
  pressKey(step, ImGuiKey_Escape);

  ctrl.getItemEditMutable().unique_id = 6000;
  ctrl.handleWindowAction({.commit_requested = true}, epProc());
  step();
  require(isModalOpenWithTitle("Duplicate Unique ID"),
          "external map UID conflict from container warns with Go To Conflict");
  jumped_to.reset();
  tapPopupButton(step, 1); // Go To Conflict
  require(jumped_to == pos_b && ctrl.isOpen(),
          "Go To Conflict from container jumps to pos_b");
  ctrl.cancel(&win, &find_dlg);
  step();

  // External container subtree mutation guard
  require(epOpen(), "open clean container");
  step();
  t_a->addContainerItem(*t_a->getItem(0), fx.makeItem(2148, 7));
  doc.bumpEpoch();
  step();
  require(!modal_host.isModalOpen() &&
              ctrl.getContainerSession()
                      .getWorkingRoot()
                      ->getContainerItems()
                      .size() == 4u,
          "clean container must auto-reload external changes without prompt");

  ctrl.getItemEditMutable().action_id = 777;
  t_a->getItem(0)->getMutableContainerItem(0)->setActionId(333);
  doc.bumpEpoch();
  step();
  require(isModalOpenWithTitle("External Container Changes") &&
              feedback.frontModal()->options.size() == 3u &&
              feedback.frontModal()->options[2].label == "Close Without Saving",
          "dirty container must prompt on external subtree mutation with 'Close Without Saving'");
  pressKey(step, ImGuiKey_Escape);
  require(!ctrl.isOpen() && !modal_host.isModalOpen() &&
              t_a->getItem(0)->getActionId() == 0u &&
              t_a->getItem(0)->getContainerItems()[0]->getActionId() == 333u,
          "Esc on external container conflict closes without overwriting");

  require(epOpen(), "reopen for Reload External");
  ctrl.getItemEditMutable().action_id = 888;
  t_a->getItem(0)->setActionId(222);
  doc.bumpEpoch();
  step();
  require(modal_host.isModalOpen() &&
              ctrl.getContainerSession().hasUnacknowledgedExternalDivergence(
                  map),
          "external conflict prompt opened");
  tapPopupButton(step, 0); // Reload External
  require(ctrl.isOpen() && !modal_host.isModalOpen() &&
              ctrl.getItemEdit().action_id == 222,
          "Reload External reloads live container and discards local edits");

  ctrl.getItemEditMutable().action_id = 999;
  t_a->getItem(0)->setActionId(444);
  doc.bumpEpoch();
  step();
  require(modal_host.isModalOpen() &&
              ctrl.getContainerSession().hasUnacknowledgedExternalDivergence(
                  map),
          "external conflict prompt opened for Keep & Overwrite");
  tapPopupButton(step, 1); // Keep & Overwrite
  require(ctrl.isOpen() && !modal_host.isModalOpen() &&
              !ctrl.getContainerSession().hasUnacknowledgedExternalDivergence(
                  map) &&
              ctrl.getItemEdit().action_id == 999,
          "Keep & Overwrite preserves local edit without closing");

  // Unrelated map edit after Keep & Overwrite must NOT re-prompt
  t_b->addItem(fx.makeItem(2376));
  doc.bumpEpoch();
  step();
  require(ctrl.isOpen() && !modal_host.isModalOpen() &&
              !ctrl.getContainerSession().hasUnacknowledgedExternalDivergence(
                  map) &&
              ctrl.getItemEdit().action_id == 999,
          "unrelated map edit after Keep & Overwrite must not re-prompt");

  // Second genuine external edit on the container itself MUST re-prompt
  t_a->getItem(0)->setActionId(555);
  doc.bumpEpoch();
  step();
  require(isModalOpenWithTitle("External Container Changes"),
          "subsequent external container mutation must re-prompt after Keep & Overwrite");
  tapPopupButton(step, 1); // Keep & Overwrite again
  require(ctrl.isOpen() && !modal_host.isModalOpen() &&
              ctrl.getItemEdit().action_id == 999,
          "second Keep & Overwrite preserves local edit");

  ctrl.handleWindowAction({.commit_requested = true}, epProc());
  require(!ctrl.isOpen() && t_a->getItem(0)->getActionId() == 999u,
          "OK after Keep & Overwrite commits user edit");

  // External container mutation while an intra-window target-switch prompt is
  // queued MUST cancel the stale switch prompt so it never resurfaces behind
  // External Container Changes.
  require(epOpen(), "reopen container for stale switch cancellation check");
  ctrl.getItemEditMutable().action_id = 1234;
  const PropertyTarget other_tgt{PropertyTargetKind::Item, pos_b,
                                 t_b->getItem(0)->getInstanceId()};
  ctrl.handleWindowAction({.open_entity_properties = other_tgt}, epProc());
  step();
  require(isModalOpenWithTitle("Unsaved Changes") &&
              ctrl.hasPendingSwitchConfirmation(),
          "Precondition: intra-window switch prompt must be open");

  t_a->getItem(0)->setActionId(777);
  doc.bumpEpoch();
  step();
  require(isModalOpenWithTitle("External Container Changes") &&
              !ctrl.hasPendingSwitchConfirmation() &&
              feedback.pendingModalCount() == 1u,
          "External Container Changes must cancel queued target-switch modal");
  tapPopupButton(step, 0); // Reload External
  require(ctrl.isOpen() && !modal_host.isModalOpen() &&
              !feedback.hasPendingModals() &&
              ctrl.getItemEdit().action_id == 777,
          "Resolving External Container Changes must not resurface stale switch modal");
  ctrl.cancel(&win, &find_dlg);
  step();
}

} // namespace

TME_TEST_MAIN(ContainerPropertiesUiTests) {
  try {
    testControllerPickupableEnforcement();
    testFe5TibiaContainerStackRollbackAndAtomicCommit();
    testFe5FlushReopenAndInContainerTeleport();
    testIntraContainerUidSwapAndExternalSyncGuard();
    std::cout << "ContainerPropertiesUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "ContainerPropertiesUiTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
