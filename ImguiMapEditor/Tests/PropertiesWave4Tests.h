#pragma once

#include "Application/EditorSession.h"
#include "Controllers/MapInputController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/MapInstance.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseFieldController.h"
#include "Presentation/Dialogs/BrowseTileController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Services/AppSettings.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Properties/TileActionService.h"
#include "Services/ViewSettings.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/BrowseFieldDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Map/MapContextMenu.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <string>

namespace PropertiesWave4Tests {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::UI;
using PropertiesUiTestSupport::MockDocumentSession;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using PropertiesUiTestSupport::sendKey;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

inline void testBrowseTileWindowLifecycleAndCommitOnDeactivate() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos_a{4, 4, 7};
  const Position pos_b{6, 6, 7};

  Tile *tile_a = map.getOrCreateTile(pos_a);
  tile_a->setGround(fx.makeItem(100));
  tile_a->addItem(fx.makeItem(2376)); // Sword (bottom of stack)
  tile_a->addItem(fx.makeItem(2597)); // Letter (top of stack)
  const uint64_t sword_a_id = tile_a->getItem(0)->getInstanceId();
  const uint64_t letter_a_id = tile_a->getItem(1)->getInstanceId();

  Tile *tile_b = map.getOrCreateTile(pos_b);
  tile_b->setGround(fx.makeItem(100));
  auto coin_b = fx.makeItem(2148, 42);
  coin_b->setActionId(777);
  tile_b->addItem(std::move(coin_b));
  const uint64_t coin_b_id = tile_b->getItem(0)->getInstanceId();

  Services::AppSettings app_settings;
  Services::ViewSettings view_settings;
  PropertyUniquenessIndex uid_index;
  doc.setUniquenessIndex(&uid_index);

  BrowseTileWindow bt;
  ConfirmationDialog bt_confirm;
  BrowseTileController bt_ctrl;
  bool visible = true;
  auto renderBt = [&](bool attach_doc = true) {
    runImGuiFrame([&]() {
      bt_ctrl.processFrame({
          .window = &bt,
          .confirm_dialog = &bt_confirm,
          .document = attach_doc ? &doc : nullptr,
          .history = attach_doc ? &doc : nullptr,
          .client_data = attach_doc ? &fx.cd : nullptr,
          .brushes = &fx.brushes,
          .mutable_brushes = &fx.brushes,
          .app_settings = &app_settings,
          .view_settings = &view_settings,
          .uniqueness_index = attach_doc ? &uid_index : nullptr,
          .active_session_id = attach_doc ? 1u : 0u,
          .p_visible = &visible,
          .show_notifications = false,
      });
    });
  };

  // 1) Deferred instance_id selection picks the non-topmost Sword on pos_a.
  doc.getSelectionService().selectTile(&map, pos_a);
  bt.selectEntityByInstanceId(sword_a_id);
  require(bt.hasPendingSelection(),
          "selectEntityByInstanceId must store deferred selection before render");

  renderBt();
  require(!bt.hasPendingSelection() &&
              bt.getCurrentPosition() == pos_a &&
              bt.getSelectedTarget().kind == PropertyTargetKind::Item &&
              bt.getSelectedTarget().instance_id == sword_a_id,
          "Deferred instance_id selection must resolve exact non-topmost item on render");

  // 2) Commit-on-deactivation: multi-char typing "1234" into Action ID produces
  //    ZERO commits while typing and exactly 1 undo step on Enter.
  ImGuiWindow *props_child = nullptr;
  for (ImGuiWindow *win : GImGui->Windows) {
    if (win && std::string_view(win->Name).find("##BrowseTilePropsScroll") !=
                   std::string_view::npos) {
      props_child = win;
      break;
    }
  }
  require(props_child != nullptr,
          "BrowseTileWindow must create ##BrowseTilePropsScroll child");
  const ImGuiID scope_id =
      ImHashStr("BrowseTileItemProps", 0, props_child->IDStack.back());
  const ImGuiID aid_widget_id = ImHashStr("##ActionId", 0, scope_id);

  ImGui::ActivateItemByID(aid_widget_id);
  renderBt();
  // Clear initial "0" via Backspace then type "1", "2", "3", "4" across frames
  sendKey(ImGuiKey_Backspace, true);
  renderBt();
  sendKey(ImGuiKey_Backspace, false);

  for (const char ch : {'1', '2', '3', '4'}) {
    ImGui::GetIO().AddInputCharacter(static_cast<unsigned int>(ch));
    renderBt();
    require(tile_a->getItem(0)->getActionId() == 0u &&
                doc.getHistoryManager().entryCount() == 0u,
            "Multi-char typing in CommitOnDeactivate mode must NOT commit mid-typing");
  }

  sendKey(ImGuiKey_Enter, true);
  renderBt();
  sendKey(ImGuiKey_Enter, false);
  renderBt();

  require(tile_a->getItem(0)->getActionId() == 1234u &&
              doc.getHistoryManager().entryCount() == 1u,
          "Pressing Enter must commit multi-char Action ID in exactly 1 undo step");

  // External undo/redo must synchronize BrowseTileWindow via epoch/revision
  require(!doc.undo().empty() && tile_a->getItem(0)->getActionId() == 0u,
          "Undo must revert committed BrowseTileWindow Action ID");
  renderBt();
  require(bt.getItemEdit().action_id == 0,
          "BrowseTileWindow must refresh edit buffers after external undo");

  require(!doc.redo().empty() && tile_a->getItem(0)->getActionId() == 1234u,
          "Redo must reapply BrowseTileWindow Action ID");
  renderBt();
  require(bt.getItemEdit().action_id == 1234,
          "BrowseTileWindow must refresh edit buffers after external redo");

  // 3) Tile-change reset: selecting pos_b resets selection to pos_b's coin
  doc.getSelectionService().clear();
  doc.getSelectionService().selectTile(&map, pos_b);
  renderBt();
  require(bt.getCurrentPosition() == pos_b &&
              bt.getSelectedTarget().kind == PropertyTargetKind::Item &&
              bt.getSelectedTarget().instance_id == coin_b_id &&
              bt.getItemEdit().action_id == 777 &&
              bt.getItemEdit().count == 42,
          "Changing tile selection must reset inspector target and reload buffers");
  require(bt.getSelectedTarget().instance_id != letter_a_id,
          "Tile change must never retain stale target from previous tile");

  // 4) Unloading map (document=nullptr) resets ALL inspector/selection state cleanly
  bt.selectEntityByInstanceId(coin_b_id);
  renderBt(false);
  require(!bt.getCurrentPosition().isValid() &&
              !bt.getSelectedTarget().isValid() &&
              !bt.hasPendingSelection() &&
              bt.getItemEdit().action_id == 0 &&
              bt.getValidation().issues.empty(),
          "Unloading map must reset all inspector, selection, and pending state");
}

inline void testBe7MapContextActionDispatcher() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  // Register a border-layer item (101) for BORDER_IS_GROUND testing
  {
    ItemType border;
    border.server_id = 101;
    border.client_id = 101;
    border.name = "grass border";
    border.flags = ItemFlag::AlwaysOnBottom;
    border.always_on_top_order = 1;
    fx.cd.getItemTypes().push_back(std::move(border));
    fx.cd.rebuildItemIndexes();
  }

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos_border{3, 3, 7};
  Tile *t_border = map.getOrCreateTile(pos_border);
  t_border->setGround(fx.makeItem(100));
  t_border->addItem(fx.makeItem(101)); // border-layer item
  const uint64_t ground_id = t_border->getGround()->getInstanceId();

  const Position pos_chair{5, 5, 7};
  Tile *t_chair = map.getOrCreateTile(pos_chair);
  t_chair->setGround(fx.makeItem(100));
  t_chair->addItem(fx.makeItem(1650)); // Rotatable chair -> 1651
  const uint64_t chair_id = t_chair->getItem(0)->getInstanceId();

  // 1) BORDER_IS_GROUND capability resolution: Ground + border selected ->
  //    Properties is enabled and resolves to ground!
  doc.getSelectionService().selectGroundAndBorders(&map, pos_border, true,
                                                   &fx.cd);
  require(doc.getSelectionService().getEntriesAt(pos_border).size() == 2u,
          "Precondition: ground + border item both selected");
  const auto cap = PropertyTargetResolver::resolveContextMenuCapability(
      map, &doc.getSelectionService(), pos_border,
      {.item_store = &fx.cd.getItemDefinitionStore()});
  require(cap.selection_class == TileSelectionClassification::GroundWithBorders &&
              cap.can_open_properties &&
              cap.properties_target.kind == PropertyTargetKind::Item &&
              cap.properties_target.instance_id == ground_id,
          "BE-7: BORDER_IS_GROUND selection must enable Properties targeting ground");

  EntityPropertiesWindow props_win;
  ConfirmationDialog props_confirm;
  EntityPropertiesController props_ctrl;
  BrowseFieldDialog bf_dlg;
  BrowseFieldController bf_ctrl;
  BrowseTileWindow bt_win;
  Services::ViewSettings view_settings;
  view_settings.show_browse_tile = false;

  const MapContextActionDispatcher::Context disp_ctx{
      .document = &doc,
      .history = &doc,
      .session_id = 77,
      .client_data = &fx.cd,
      .view_settings = &view_settings,
      .brush_registry = &fx.brushes,
      .browse_tile = &bt_win,
      .entity_properties_controller = &props_ctrl,
      .entity_properties_window = &props_win,
      .properties_confirm = &props_confirm,
      .browse_field_controller = &bf_ctrl,
      .browse_field_dialog = &bf_dlg,
      .show_notifications = false,
  };

  // 2) OpenPropertiesAction dispatches to EntityPropertiesController
  require(MapContextActionDispatcher::dispatch(
              UI::ContextActions::OpenPropertiesAction{
                  .target = cap.properties_target},
              disp_ctx) &&
              props_ctrl.isOpen() && props_win.isOpen() &&
              props_ctrl.getTarget().instance_id == ground_id,
          "BE-7: OpenPropertiesAction must open EntityPropertiesController on ground");
  props_ctrl.cancel(&props_win, &props_confirm);

  // 3) BrowseFieldAction opens separate BrowseFieldDialog popup WITHOUT
  //    opening dockable BrowseTileWindow
  require(MapContextActionDispatcher::dispatch(
              UI::ContextActions::BrowseFieldAction{
                  .pos = pos_chair, .initial_item_instance_id = chair_id},
              disp_ctx) &&
              bf_ctrl.isOpen() && bf_dlg.isOpen() &&
              bf_ctrl.getTilePosition() == pos_chair &&
              bf_dlg.getSelectedInstanceId() == chair_id &&
              !view_settings.show_browse_tile,
          "BE-7: BrowseFieldAction must open BrowseFieldDialog popup without opening BrowseTileWindow");
  bf_ctrl.cancel(&bf_dlg);

  // 4) TilePropertiesAction opens dockable BrowseTileWindow and queues deferred
  //    instance_id selection WITHOUT opening BrowseFieldDialog
  require(MapContextActionDispatcher::dispatch(
              UI::ContextActions::TilePropertiesAction{
                  .pos = pos_chair, .initial_entity_instance_id = chair_id},
              disp_ctx) &&
              view_settings.show_browse_tile && bt_win.isVisible() &&
              bt_win.hasPendingSelection() && !bf_ctrl.isOpen(),
          "BE-7: TilePropertiesAction must open BrowseTileWindow with deferred selection");

  // 5) RotateItemAction rotates via TileActionService with full Undo/Redo
  require(MapContextActionDispatcher::dispatch(
              UI::ContextActions::RotateItemAction{.pos = pos_chair,
                                                   .instance_id = chair_id},
              disp_ctx) &&
              t_chair->getItem(0)->getServerId() == 1651u && doc.canUndo(),
          "BE-7: RotateItemAction must rotate item and record undo history");
  require(!doc.undo().empty() && t_chair->getItem(0)->getServerId() == 1650u,
          "BE-7: Undo after RotateItemAction must restore original item ID");
  require(!doc.redo().empty() && t_chair->getItem(0)->getServerId() == 1651u,
          "BE-7: Redo after RotateItemAction must re-apply rotated item ID");
}

inline void testBe1SessionUidIndexAndFe3InputHooks() {
  PropertiesTestFixture fx;
  auto map = std::make_unique<ChunkedMap>();
  map->createNew(32, 32, 1098);
  const Position p1{2, 2, 7};
  const Position p2{8, 8, 7};
  Tile *t1 = map->getOrCreateTile(p1);
  t1->setGround(fx.makeItem(100));
  auto sword1 = fx.makeItem(2376);
  sword1->setUniqueId(5000);
  t1->addItem(std::move(sword1));

  Tile *t2 = map->getOrCreateTile(p2);
  t2->setGround(fx.makeItem(100));
  t2->addItem(fx.makeItem(2376));

  auto doc = std::make_unique<MapInstance>(std::move(map));
  AppLogic::EditorSession session(std::move(doc), 1, &fx.cd);

  // BE-1: EditorSession UID index builds, tracks notifyTilesMutated, undo/redo, invalidate
  session.getUniquenessIndex().ensureBuilt(*session.getMap());
  require(session.getUniquenessIndex().countOccurrences(5000) == 1u,
          "EditorSession UID index must index initial UID 5000");

  auto &hist = session.getHistoryManager();
  hist.beginOperation("Set UID", Domain::History::ActionType::Properties);
  hist.recordTileBefore(p2, session.getMap()->getTile(p2));
  session.getMap()->getTile(p2)->getItem(0)->setUniqueId(5000);
  hist.endOperation(session.getMap());
  const std::array<Position, 1> mut_p2{p2};
  session.notifyTilesMutated(mut_p2);
  require(session.getUniquenessIndex().countOccurrences(5000) == 2u,
          "notifyTilesMutated must incrementally update EditorSession UID index");

  require(!session.undo().empty() &&
              session.getUniquenessIndex().countOccurrences(5000) == 1u,
          "EditorSession::undo() must incrementally update UID index");
  require(!session.redo().empty() &&
              session.getUniquenessIndex().countOccurrences(5000) == 2u,
          "EditorSession::redo() must incrementally update UID index");

  session.invalidateUniquenessIndex();
  require(!session.getUniquenessIndex().isBuilt(),
          "invalidateUniquenessIndex must mark index unbuilt for lazy rebuild");

  // FE-3 & Double-click in MapInputController
  Domain::SelectionSettings sel_settings;
  Services::AppSettings app_settings;
  Controllers::MapInputController input(sel_settings, &fx.cd);
  input.setAppSettings(&app_settings);

  std::optional<PropertyTarget> opened_target;
  input.setOpenPropertyTargetCallback(
      [&](const PropertyTarget &t) { opened_target = t; });

  // Double-click gated off when doubleClickOpensProperties == false
  app_settings.doubleClickOpensProperties = false;
  input.onDoubleClick(p1, {16.0f, 16.0f}, &session, 1.0f, 0);
  require(!opened_target.has_value(),
          "Double-click must be suppressed when doubleClickOpensProperties is false");

  // Double-click preserves multi-tile selection (unique tiles > 1)
  app_settings.doubleClickOpensProperties = true;
  session.getSelectionService().selectTile(session.getMap(), p1);
  session.getSelectionService().selectTile(session.getMap(), p2);
  require(session.getSelectionService().getUniqueTileCount() == 2u,
          "Precondition: 2 tiles selected");
  input.onDoubleClick(p2, {16.0f, 16.0f}, &session, 1.0f, 0);
  require(opened_target.has_value() && opened_target->pos == p2 &&
              session.getSelectionService().getUniqueTileCount() == 2u,
          "Double-click with multi-tile selection must inspect cursor tile without wiping selection");

  // FE-3 Teleport Eyedropper hooks: LMB picks tile without altering selection; RMB cancels without context menu
  bool picking = true;
  std::optional<Position> picked_pos;
  input.setTeleportPickHooks({
      .is_picking = [&]() { return picking; },
      .on_pick = [&](const Position &p) {
        picked_pos = p;
        picking = false;
        return true;
      },
      .on_cancel = [&]() { picking = false; },
  });

  input.onLeftClick(p1, 0, {16.0f, 16.0f}, &session, 1.0f, 0);
  require(picked_pos == p1 && !picking &&
              session.getSelectionService().getUniqueTileCount() == 2u,
          "FE-3 LMB pick must capture tile position and preserve selection");

  picking = true;
  input.onRightClick(p1, 0, {16.0f, 16.0f}, &session, 1.0f, 0);
  require(!picking && !input.shouldShowContextMenu(),
          "FE-3 RMB during picking must cancel picking without opening context menu");
}

inline void testMigratedLegacyPropertyRegressions() {
  PropertiesTestFixture fx;
  {
    ItemType sign{};
    sign.server_id = 1431;
    sign.client_id = 1431;
    sign.name = "Sign";
    sign.flags = ItemFlag::CanReadText;
    fx.cd.getItemTypes().push_back(sign);
    ItemType pod{};
    pod.server_id = 35973;
    pod.client_id = 35973;
    pod.name = "Podium";
    pod.item_type = ItemTypeEnum::Podium;
    fx.cd.getItemTypes().push_back(pod);
    fx.cd.rebuildItemIndexes();
  }
  const auto &store = fx.cd.getItemDefinitionStore();
  ChunkedMap map;
  map.createNew(32, 32, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  Domain::History::HistoryManager hist;
  Services::Selection::SelectionService sel;
  const Position p{4, 4, 7};
  Tile *tile = map.getOrCreateTile(p);

  require(TileActionService::planTileFlagToggle(map, p, TileFlag::ProtectionZone, "PZ")
              .blocked_missing_ground,
          "PZ toggle without ground must set blocked_missing_ground");
  tile->setGround(fx.makeItem(100));
  tile->setCreature(std::make_unique<Creature>("Orc", 60, 2, false));
  tile->setSpawn(std::make_unique<Spawn>(p, 5, SpawnKind::Monster | SpawnKind::Npc, 5));

  // Creature/Spawn self-assign preserves instance_id; copy resets to 0.
  Creature *cr = tile->getCreature();
  Spawn *sp = tile->getSpawn();
  const uint64_t cr_id = cr->getInstanceId(), sp_id = sp->getInstanceId();
  *cr = static_cast<const Creature &>(*cr);
  *sp = static_cast<const Spawn &>(*sp);
  require(cr->getInstanceId() == cr_id && Creature(*cr).getInstanceId() == 0u &&
              sp->getInstanceId() == sp_id && Spawn(*sp).getInstanceId() == 0u,
          "Creature/Spawn self-assignment must preserve instance_id; copy resets to 0");

  // Unified spawn edit with stale non-zero npc_radius normalizes npc_radius to 0,
  // and a subsequent unchanged edit once normalized is a strict no-op.
  const auto sp_norm = PropertyPlanner::planSpawnEdit(
      map, {PropertyTargetKind::Spawn, p, sp_id}, {.radius = 5, .npc_radius = 5});
  require(sp_norm.has_changes && sp_norm.spawn_changed && sp_norm.npc_radius == 0 &&
              PropertyApplier::applySpawnEdit(map, &hist, &sel, sp_norm).applied &&
              tile->getSpawn()->radius == 5 && tile->getSpawn()->npc_radius == 0,
          "Unified spawn edit must normalize stale non-zero npc_radius to 0");
  const uint32_t rev0 = map.getRevision();
  const size_t hist_before = hist.entryCount();
  const auto sp_noop = PropertyPlanner::planSpawnEdit(
      map, {PropertyTargetKind::Spawn, p, sp_id}, {.radius = 5});
  require(!sp_noop.has_changes &&
              !PropertyApplier::applySpawnEdit(map, &hist, &sel, sp_noop).applied &&
              hist.entryCount() == hist_before && map.getRevision() == rev0,
          "Unchanged unified spawn edit with npc_radius==0 must be a no-op");

  // Delete ground clears SelectionService + undo restores ground.
  sel.selectGround(&map, p);
  const PropertyTarget g_tgt{PropertyTargetKind::Item, p, tile->getGround()->getInstanceId()};
  require(TileActionService::applyTileEntityDelete(
              map, &hist, &sel, TileActionService::planTileEntityDelete(map, g_tgt))
                  .applied &&
              !tile->hasGround() && !sel.isGroundSelected(p) &&
              !hist.undo(&map, &store, &sel).empty() && tile->hasGround(),
          "Ground delete must clear selection and undo cleanly");

  // Zero-alloc traversal/rejection + unset teleport/podium AID-only no-materialize.
  tile->addItem(fx.makeItem(2376));  // plain sword
  tile->addItem(fx.makeItem(1387));  // unset teleport
  tile->addItem(fx.makeItem(35973)); // fresh podium
  tile->addItem(fx.makeItem(2597));  // writable letter
  tile->addItem(fx.makeItem(1431));  // readable-only sign
  auto pre = fx.makeItem(2376);
  pre->setText("Preexisting OTBM text");
  tile->addItem(std::move(pre));

  const Item *plain = tile->getItem(0);
  const auto plain_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *plain, tile, &store, map.getVersion());
  require(!plain->hasExtendedAttributes() &&
              PropertyPlanner::findItemByInstanceId(map, p, 999999ULL) == nullptr &&
              !plain->hasExtendedAttributes(),
          "Lookup miss must not allocate ExtendedAttributes on plain item");
  require(!PropertyPlanner::planItemEdit(
               map, {PropertyTargetKind::Item, p, plain->getInstanceId()},
               plain_caps, {.text = "ignored", .teleport_dest = p, .door_id = 9})
               .has_changes &&
              !plain->hasExtendedAttributes(),
          "Rejected non-applicable edits must not allocate ExtendedAttributes");

  const Item *tp = tile->getItem(1);
  require(PropertyApplier::applyItemEdit(
              map, &hist, nullptr,
              PropertyPlanner::planItemEdit(
                  map, {PropertyTargetKind::Item, p, tp->getInstanceId()},
                  PropertyCapabilityResolver::resolveItemCapabilities(
                      *tp, tile, &store, map.getVersion()),
                  {.action_id = 4001}))
                  .applied &&
              tp->getTeleportDestination() == nullptr,
          "Editing AID on unset teleport must not materialize (0,0,0)");

  const Item *pod = tile->getItem(2);
  require(PropertyApplier::applyItemEdit(
              map, &hist, nullptr,
              PropertyPlanner::planItemEdit(
                  map, {PropertyTargetKind::Item, p, pod->getInstanceId()},
                  PropertyCapabilityResolver::resolveItemCapabilities(
                      *pod, tile, &store, map.getVersion()),
                  {.action_id = 3001}))
                  .applied &&
              !pod->hasPodiumOutfit(),
          "Editing AID on fresh podium must not materialize PodiumData");

  // Lossless >4096B text, readable-only sign, and clearing preexisting text.
  const std::string huge_text = std::string(4300, 'T') + "\nEnd";
  const Item *letter = tile->getItem(3);
  require(PropertyApplier::applyItemEdit(
              map, &hist, nullptr,
              PropertyPlanner::planItemEdit(
                  map, {PropertyTargetKind::Item, p, letter->getInstanceId()},
                  PropertyCapabilityResolver::resolveItemCapabilities(
                      *letter, tile, &store, map.getVersion()),
                  {.text = huge_text}))
                  .applied &&
              letter->getText() == huge_text &&
              !hist.undo(&map, &store).empty() && tile->getItem(3)->getText().empty() &&
              !hist.redo(&map, &store).empty() && tile->getItem(3)->getText() == huge_text,
          ">4096B text must round-trip losslessly through PropertyApplier & undo/redo");

  const Item *sign = tile->getItem(4);
  const auto sign_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *sign, tile, &store, map.getVersion());
  require(sign_caps.shows_text_section &&
              PropertyApplier::applyItemEdit(
                  map, &hist, nullptr,
                  PropertyPlanner::planItemEdit(
                      map, {PropertyTargetKind::Item, p, sign->getInstanceId()},
                      sign_caps, {.text = "Readable sign"}))
                  .applied,
          "Readable-only sign must support text edit");

  const Item *pre_item = tile->getItem(5);
  const auto pre_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *pre_item, tile, &store, map.getVersion());
  require(pre_caps.shows_text_section &&
              PropertyApplier::applyItemEdit(
                  map, &hist, nullptr,
                  PropertyPlanner::planItemEdit(
                      map, {PropertyTargetKind::Item, p, pre_item->getInstanceId()},
                      pre_caps, {.text = ""}))
                  .applied &&
              !PropertyCapabilityResolver::resolveItemCapabilities(
                   *tile->getItem(5), tile, &store, map.getVersion())
                   .shows_text_section,
          "Clearing preexisting text must downgrade shows_text_section");
}

inline void testAuditFixRegressions() {
  using UI::Properties::ContainerGridActionKind;
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos{5, 5, 7}, dest{8, 8, 7}, door2_pos{6, 5, 7};
  map.getOrCreateTile(dest)->setGround(fx.makeItem(100));
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(fx.makeItem(100));

  // (a) FE-5: CloseContainerPanel, OpenContainerSlot on active container, AddAtSlot/RemoveSlot/CopyContents preserve edits
  auto bp = fx.makeItem(1988);
  Item *bp_ptr = bp.get();
  tile->addItem(std::move(bp));
  auto bag = fx.makeItem(1987);
  Item *bag_ptr = bag.get();
  tile->addContainerItem(*bp_ptr, std::move(bag));
  tile->addContainerItem(*bag_ptr, fx.makeItem(2148, 5)); // coin inside bag
  tile->addContainerItem(*bp_ptr, fx.makeItem(1387));     // teleport in root slot 1
  tile->addContainerItem(*bp_ptr, fx.makeItem(2376));     // sword in root slot 2

  EntityPropertiesWindow win;
  ConfirmationDialog confirm;
  UI::Dialogs::FindItemDialog find_dlg;
  EntityPropertiesController ctrl;
  auto procCtx = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win, .confirm_dialog = &confirm, .find_item_dialog = &find_dlg,
        .document = &doc, .history = &doc, .client_data = &fx.cd,
        .brushes = &fx.brushes, .active_session_id = 88, .show_notifications = false};
  };
  require(ctrl.openForTarget({PropertyTargetKind::Item, pos, bp_ptr->getInstanceId()},
                             {.window = &win, .confirm_dialog = &confirm,
                              .find_item_dialog = &find_dlg, .map = &map,
                              .client_data = &fx.cd, .brushes = &fx.brushes,
                              .session_id = 88, .map_mutation_epoch = doc.getMapMutationEpoch(),
                              .show_notifications = false}),
          "Audit(a): open container failed");

  // Open nested bag -> select coin -> edit AID=4444 -> CloseContainerPanel must flush coin edit!
  ctrl.handleWindowAction({.container_action = {ContainerGridActionKind::OpenContainerSlot, 0, 0}}, procCtx());
  ctrl.handleWindowAction({.container_action = {ContainerGridActionKind::SelectSlot, 1, 0}}, procCtx());
  ctrl.getItemEditMutable().action_id = 4444;
  ctrl.handleWindowAction({.container_action = {ContainerGridActionKind::CloseContainerPanel, 1, 0}}, procCtx());
  const Item *w_bag = ctrl.getContainerSession().getItemAt(ContainerPath{0u});
  require(ctrl.getContainerSession().getActiveItemPath() == ContainerPath{0u} &&
              w_bag && w_bag->getContainerItems()[0]->getActionId() == 4444u,
          "Audit(a): CloseContainerPanel must flush unsaved nested child edit");

  // Edit already-active Bag AID=5555 -> re-open via OpenContainerSlot must preserve unsaved item_edit_!
  ctrl.getItemEditMutable().action_id = 5555;
  ctrl.handleWindowAction({.container_action = {ContainerGridActionKind::OpenContainerSlot, 0, 0}}, procCtx());
  require(ctrl.getContainerSession().getOpenContainers().size() == 2u &&
              ctrl.getItemEdit().action_id == 5555,
          "Audit(a): OpenContainerSlot on already-active container must not overwrite item_edit_");

  // Invalid AID=50 blocks CopyContents, AddAtSlot, and unrelated RemoveSlot
  ctrl.getItemEditMutable().action_id = 50;
  ctrl.handleWindowAction({.container_action = {ContainerGridActionKind::CopyContents, 0, 0}}, procCtx());
  require(ctrl.getValidation().hasErrors() && !ctrl.getContainerSession().hasClipboardContents(),
          "Audit(a): invalid edit must block CopyContents");
  ctrl.handleWindowAction({.container_action = {ContainerGridActionKind::AddAtSlot, 0, 3}}, procCtx());
  require(!ctrl.ownsFindItemPicker(), "Audit(a): invalid edit must block AddAtSlot");
  ctrl.handleWindowAction({.container_action = {ContainerGridActionKind::RemoveSlot, 0, 2}}, procCtx());
  require(ctrl.getContainerSession().getWorkingRoot()->getContainerItems().size() == 3u,
          "Audit(a): invalid edit must block unrelated RemoveSlot");

  // Valid AID=6666 survives AddAtSlot + handleFindItemResult without overwriting unsaved edits
  ctrl.getItemEditMutable().action_id = 6666;
  ctrl.handleWindowAction({.container_action = {ContainerGridActionKind::AddAtSlot, 0, 3}}, procCtx());
  require(ctrl.ownsFindItemPicker(), "Audit(a): AddAtSlot must open picker");
  ctrl.getItemEditMutable().action_id = 6667;
  find_dlg.close();
  require(ctrl.handleFindItemResult(
              UI::Dialogs::ConfirmItemAction{.is_creature = false, .server_id = 2376, .display_name = "Sword"},
              &fx.cd, &map, &fx.brushes, false) &&
              ctrl.getItemEdit().action_id == 6667,
          "Audit(a): handleFindItemResult must not clobber unsaved item_edit_");

  // (b) FE-3 picking for Teleport inside FE-5 container -> switch slot -> commit OK
  ctrl.handleWindowAction({.container_action = {ContainerGridActionKind::SelectSlot, 0, 1}}, procCtx());
  ctrl.handleWindowAction({.pick_teleport_on_map = true}, procCtx());
  require(ctrl.isPickingTeleportDestination() && ctrl.handleTeleportPickClick(dest, &map) &&
              !ctrl.isPickingTeleportDestination() && ctrl.getItemEdit().teleport_dest == dest,
          "Audit(b): FE-3 pick inside container must set teleport_dest");
  ctrl.handleWindowAction({.container_action = {ContainerGridActionKind::SelectSlot, 0, 2}}, procCtx());
  ctrl.getItemEditMutable().action_id = 7777;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  const Item *live_bp = tile->getItem(0);
  require(!ctrl.isOpen() && live_bp->getContainerItems()[0]->getActionId() == 6667u &&
              live_bp->getContainerItems()[0]->getContainerItems()[0]->getActionId() == 4444u &&
              live_bp->getContainerItems()[1]->getTeleportDestination() &&
              *live_bp->getContainerItems()[1]->getTeleportDestination() == dest &&
              live_bp->getContainerItems()[2]->getActionId() == 7777u,
          "Audit(a+b): container commit must preserve all nested edits and FE-3 teleport");

  // (c)+(d) Opening Teleport with teleport_picking_active=true does not steal focus to ##PosX,
  //         and same-frame cancelTeleportPicking() + Esc keeps EntityPropertiesWindow open!
  tile->addItem(fx.makeItem(1387));
  const uint64_t tp_id = tile->getItem(1)->getInstanceId();
  require(ctrl.openForTarget({PropertyTargetKind::Item, pos, tp_id},
                             {.window = &win, .confirm_dialog = &confirm, .map = &map,
                              .client_data = &fx.cd, .brushes = &fx.brushes,
                              .session_id = 88, .map_mutation_epoch = doc.getMapMutationEpoch(),
                              .show_notifications = false}),
          "Audit(d): open teleport failed");
  ctrl.startTeleportPicking();
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  require(ctrl.isPickingTeleportDestination() && !ImGui::GetIO().WantTextInput,
          "Audit(d): opening with teleport_picking_active must not focus ##PosX");

  ctrl.getItemEditMutable().action_id = 2345;
  ctrl.cancelTeleportPicking(); // Simulates HotkeyController pre-render Esc cancel
  sendKey(ImGuiKey_Escape, true);
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  sendKey(ImGuiKey_Escape, false);
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  require(ctrl.isOpen() && win.isOpen() && ctrl.getItemEdit().action_id == 2345,
          "Audit(c): same-frame cancelTeleportPicking + Esc must keep window and edits open");
  sendKey(ImGuiKey_Escape, true);
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  sendKey(ImGuiKey_Escape, false);
  require(!ctrl.isOpen() && !win.isOpen(),
          "Audit(c): next-frame Esc after picking ended must close EntityPropertiesWindow");

  // (5) DuplicateDoorId offers "Go To Conflict"
  auto h = std::make_unique<House>(1);
  h->addTile(pos);
  h->addTile(door2_pos);
  map.addHouse(std::move(h));
  tile->setHouseId(1);
  Tile *t2 = map.getOrCreateTile(door2_pos);
  t2->setHouseId(1);
  t2->setGround(fx.makeItem(100));
  auto d1 = fx.makeItem(1209);
  d1->setDoorId(7);
  tile->addItem(std::move(d1));
  t2->addItem(fx.makeItem(1209));
  require(ctrl.openForTarget({PropertyTargetKind::Item, door2_pos, t2->getItem(0)->getInstanceId()},
                             {.window = &win, .confirm_dialog = &confirm, .map = &map,
                              .client_data = &fx.cd, .brushes = &fx.brushes,
                              .session_id = 88, .map_mutation_epoch = doc.getMapMutationEpoch(),
                              .show_notifications = false}),
          "Audit(5): open door2 failed");
  ctrl.getItemEditMutable().door_id = 7;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  require(confirm.isOpen() && confirm.getExtraActionLabel() == "Go To Conflict",
          "Audit(5): DuplicateDoorId warning must offer Go To Conflict");
  ctrl.cancel(&win, &confirm, &find_dlg);
}

inline void runAll() {
  testBrowseTileWindowLifecycleAndCommitOnDeactivate();
  std::cout
      << "[PASS] BrowseTileWindow (setMap reset, tile-change reset, CommitOnDeactivate 1-undo, deferred instance_id)\n";
  testBe7MapContextActionDispatcher();
  std::cout
      << "[PASS] BE-7 MapContextActionDispatcher (border_is_ground, BrowseField vs TileProperties, OpenProperties, RotateItem undo)\n";
  testBe1SessionUidIndexAndFe3InputHooks();
  std::cout
      << "[PASS] BE-1 EditorSession UID index & FE-3 MapInputController eyedropper / double-click\n";
  testMigratedLegacyPropertyRegressions();
  std::cout
      << "[PASS] Migrated legacy property regressions (EntityInstanceToken, zero-alloc, >4096B text, podium/teleport AID-only)\n";
  testAuditFixRegressions();
  std::cout
      << "[PASS] Audit fix regressions (FE-5 flush/reopen, FE-3 in-container & Esc/focus, DoorId Go To Conflict)\n";
}

} // namespace PropertiesWave4Tests
