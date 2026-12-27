#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/DoodadAlternative.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Outfit.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseFieldController.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Services/Properties/EntityBrushResolver.h"
#include "Services/Properties/PropertyTypes.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/Properties/BrowseFieldDialog.h"
#include "UI/Map/MapContextMenuHelpers.h"
#include "UI/Widgets/Properties/TileEntitiesSection.h"
#include "UI/Widgets/Properties/TileStackTypes.h"
#include "UI/Widgets/Properties/TileStackView.h"
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::UI;
using namespace MapEditor::UI::Properties;
using PropertiesUiTestSupport::clickPopupAtY;
using PropertiesUiTestSupport::clickScreenPos;
using PropertiesUiTestSupport::doubleClickScreenPos;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::MockDocumentSession;
using PropertiesUiTestSupport::openContextPopupAt;
using PropertiesUiTestSupport::pressKey;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

void testControllerVariantActionsAndToolbar() {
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

  // std::variant BrowseFieldAction helpers
  const BrowseFieldAction empty_act{};
  const BrowseFieldAction close_act{BrowseFieldCloseAction{}};
  const BrowseFieldAction stack_act{
      TileStackAction{TileStackActionKind::MoveUp, sword_id, 2, false, 2376}};
  require(!hasBrowseFieldAction(empty_act) &&
              hasBrowseFieldAction(close_act) &&
              std::holds_alternative<BrowseFieldCloseAction>(close_act) &&
              hasBrowseFieldAction(stack_act) &&
              std::holds_alternative<TileStackAction>(stack_act),
          "BrowseFieldAction variant must distinguish monostate, TileStackAction, and Close");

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
  auto step = [&]() { runImGuiFrame([&]() { ctrl.processFrame(procCtx()); }); };

  // Trimmed 4-icon toolbar & topmost default selection fallback (over ground)
  require(TileStackView::kToolbarButtonCount == 4,
          "TileStackView toolbar must contain exactly 4 icon buttons");
  require(ctrl.openForTile(pos, {&dlg, &map, 50, 0u}),
          "openForTile with initial_id=0");
  step();
  require(dlg.getSelectedInstanceId() == sword_id,
          "default selection prefers topmost stacked item over ground");

  ImGuiWindow *bf_win = findWindowContaining("Browse Field###BrowseFieldDialog");
  require(bf_win != nullptr, "BrowseFieldDialog window exists");
  const float fh = ImGui::GetFrameHeight();
  const float sp_x = ImGui::GetStyle().ItemSpacing.x;
  const float tb_y = bf_win->DC.CursorStartPos.y +
                     ImGui::GetTextLineHeightWithSpacing() +
                     ImGui::GetStyle().ItemSpacing.y + fh * 0.5f;
  const float fourth_btn_x = bf_win->InnerRect.Min.x +
                             ImGui::GetStyle().WindowPadding.x +
                             (fh + sp_x) * 3.0f + fh * 0.5f;
  clickScreenPos(step, fourth_btn_x, tb_y);
  require(tile->getItemCount() == 2u,
          "4th toolbar button in BrowseFieldDialog must be Delete");
  step();
  require(dlg.getSelectedInstanceId() == door_id && !doc.undo().empty() &&
              tile->getItemCount() == 3u,
          "deleting topmost falls back to new topmost and undoes cleanly");
  ctrl.cancel(&dlg);

  // Controller action dispatch & session cancellation
  require(ctrl.openForTile(pos, {&dlg, &map, 50, sword_id}),
          "openForTile with explicit item selection");
  step();
  require(ctrl.isOpen() && dlg.isOpen() &&
              dlg.getSelectedInstanceId() == sword_id,
          "BrowseFieldDialog renders rows and keeps selection");
  require(ctrl.handleAction(
              TileStackAction{TileStackActionKind::MoveUp, sword_id, 2, false,
                              2376},
              procCtx()) &&
              tile->getItem(1)->getInstanceId() == sword_id,
          "MoveUp swaps stack order");
  require(ctrl.handleAction(
              TileStackAction{TileStackActionKind::Rotate, chair_id, 0, false,
                              1650},
              procCtx()) &&
              tile->getItem(0)->getServerId() == 1651,
          "Rotate rotates chair");
  require(ctrl.handleAction(
              TileStackAction{TileStackActionKind::SwitchDoor, door_id, 2, false,
                              1209},
              procCtx()) &&
              tile->getItem(2)->getServerId() == 1210,
          "SwitchDoor toggles door");
  require(ctrl.handleAction(
              TileStackAction{TileStackActionKind::SelectRaw, sword_id, 1, false,
                              2376},
              procCtx()) &&
              selected_raw_sid == 2376,
          "SelectRaw invokes callback");
  require(ctrl.handleAction(
              TileStackAction{TileStackActionKind::OpenProperties, sword_id, 1,
                              false, 2376},
              procCtx()) &&
              opened_props && opened_props->instance_id == sword_id,
          "OpenProperties emits target");
  require(ctrl.handleAction(
              TileStackAction{TileStackActionKind::Delete, sword_id, 1, false,
                              2376},
              procCtx()) &&
              tile->getItemCount() == 2u && !doc.undo().empty() &&
              tile->getItemCount() == 3u,
          "Delete removes item and undoes cleanly");
  require(ctrl.handleAction(BrowseFieldCloseAction{}, procCtx()) &&
              !ctrl.isOpen() && !dlg.isOpen(),
          "BrowseFieldCloseAction closes dialog");

  require(ctrl.openForTile(pos, {&dlg, &map, 50, sword_id}), "reopen");
  ctrl.cancelIfSession(99, &dlg);
  require(ctrl.isOpen(), "cancelIfSession ignores mismatched session");
  ctrl.cancelIfSession(50, &dlg);
  require(!ctrl.isOpen() && !dlg.isOpen(),
          "cancelIfSession closes matching session");
}

void testBorderUnlockDragDropAndEntityMarkers() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ItemType border_type{};
  border_type.server_id = 4542;
  border_type.client_id = 4542;
  border_type.name = "grass border";
  border_type.flags = ItemFlag::AlwaysOnBottom;
  border_type.always_on_top_order = 1;
  fx.addItemTypeIfMissing(std::move(border_type));
  fx.cd.rebuildItemIndexes();

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = toRawOtbmVersion(OtbmVersion::V4),
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
  MockDocumentSession doc(map, &fx.cd);

  const Position pos{12, 12, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(fx.makeItem(100));
  tile->addItem(fx.makeItem(4542)); // idx 0: border
  tile->addItem(fx.makeItem(1650)); // idx 1: chair
  tile->addItem(fx.makeItem(1209)); // idx 2: door
  tile->addItem(fx.makeItem(2376)); // idx 3: sword
  tile->setCreature(std::make_unique<Creature>("Dragon Lord", 90, 1, false));
  tile->setSpawn(
      std::make_unique<Spawn>(pos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));
  map.addWaypoint("North Gate", pos);
  map.addTown(1u, "Thais", pos);

  const uint64_t border_id = tile->getItem(0)->getInstanceId();
  const uint64_t chair_id = tile->getItem(1)->getInstanceId();
  const uint64_t door_id = tile->getItem(2)->getInstanceId();
  const uint64_t sword_id = tile->getItem(3)->getInstanceId();
  const uint64_t creature_id = tile->getCreature()->getInstanceId();
  const uint64_t spawn_id = tile->getSpawn()->getInstanceId();

  BrowseFieldDialog dlg;
  BrowseFieldController ctrl;
  std::optional<PropertyTarget> opened_target;

  auto procCtx = [&]() {
    return BrowseFieldController::ProcessContext{
        .dialog = &dlg, .document = &doc, .history = &doc,
        .client_data = &fx.cd, .brushes = &fx.brushes, .active_session_id = 88,
        .on_open_properties =
            [&](const PropertyTarget &t) { opened_target = t; },
        .show_notifications = false};
  };
  auto step = [&]() { runImGuiFrame([&]() { ctrl.processFrame(procCtx()); }); };

  require(ctrl.openForTile(pos, {&dlg, &map, 88, border_id}),
          "open BrowseFieldDialog on border");
  ApplyDocumentDarkTheme();
  step();
  require(dlg.isOpen() && dlg.isSelectedRowBorder() &&
              !dlg.canMoveSelectedUp() && dlg.canMoveSelectedDown(),
          "border row at index 0 keeps border tag while enabling Move Down");
  ApplyDocumentLightTheme();
  step();

  // Ground stays immovable; border & items reorder freely
  dlg.setSelectedInstanceId(tile->getGround()->getInstanceId());
  step();
  require(!dlg.canMoveSelectedUp() && !dlg.canMoveSelectedDown(),
          "Ground row remains immovable");

  dlg.setSelectedInstanceId(border_id);
  step();
  require(ctrl.handleAction(
              TileStackAction{TileStackActionKind::MoveDown, border_id, 0u,
                              false, 4542u},
              procCtx()) &&
              tile->getItem(0)->getInstanceId() == chair_id &&
              tile->getItem(1)->getInstanceId() == border_id &&
              !doc.undo().empty() &&
              tile->getItem(0)->getInstanceId() == border_id,
          "MoveDown on border row succeeds and undoes cleanly");

  dlg.setSelectedInstanceId(chair_id);
  step();
  require(!dlg.isSelectedRowBorder() && dlg.canMoveSelectedUp() &&
              dlg.canMoveSelectedDown() &&
              ctrl.handleAction(
                  TileStackAction{TileStackActionKind::MoveUp, chair_id, 1u,
                                  false, 1650u},
                  procCtx()) &&
              tile->getItem(0)->getInstanceId() == chair_id &&
              !doc.undo().empty() &&
              tile->getItem(0)->getInstanceId() == border_id,
          "MoveUp past border succeeds and undoes cleanly");

  // MoveItemToIndex across borders + Undo/Redo
  require(ctrl.handleAction(
              TileStackAction{.kind = TileStackActionKind::MoveItemToIndex,
                              .item_instance_id = sword_id,
                              .stack_index = 3u,
                              .target_stack_index = 1u},
              procCtx()) &&
              tile->getItem(1)->getInstanceId() == sword_id &&
              !doc.undo().empty() &&
              tile->getItem(3)->getInstanceId() == sword_id &&
              !doc.redo().empty() &&
              tile->getItem(1)->getInstanceId() == sword_id,
          "MoveItemToIndex reorders and round-trips Undo/Redo");

  require(ctrl.handleAction(
              TileStackAction{.kind = TileStackActionKind::MoveItemToIndex,
                              .item_instance_id = door_id,
                              .stack_index = 3u,
                              .target_stack_index = 0u},
              procCtx()) &&
              tile->getItem(0)->getInstanceId() == door_id &&
              ctrl.handleAction(
                  TileStackAction{.kind = TileStackActionKind::MoveItemToIndex,
                                  .item_instance_id = border_id,
                                  .stack_index = 1u,
                                  .target_stack_index = 0u},
                  procCtx()) &&
              tile->getItem(0)->getInstanceId() == border_id,
          "MoveItemToIndex moves items and border freely to index 0");

  // Border Properties & Delete stay enabled
  opened_target.reset();
  require(ctrl.handleAction(
              TileStackAction{TileStackActionKind::OpenProperties, border_id, 0u,
                              false, 4542u},
              procCtx()) &&
              opened_target.has_value() &&
              opened_target->instance_id == border_id &&
              ctrl.handleAction(
                  TileStackAction{TileStackActionKind::Delete, border_id, 0u,
                                  false, 4542u},
                  procCtx()) &&
              tile->getItemCount() == 3u && !doc.undo().empty() &&
              tile->getItemCount() == 4u,
          "OpenProperties and Delete remain enabled on border item");

  // Bottom Tile Entities & Markers actions + empty-entities tile smoke
  opened_target.reset();
  require(ctrl.handleAction(
              TileStackAction{.kind = TileStackActionKind::OpenCreatureProperties,
                              .item_instance_id = creature_id},
              procCtx()) &&
              opened_target->kind == PropertyTargetKind::Creature,
          "OpenCreatureProperties routes Creature target");
  opened_target.reset();
  require(ctrl.handleAction(
              TileStackAction{.kind = TileStackActionKind::OpenSpawnProperties,
                              .item_instance_id = spawn_id},
              procCtx()) &&
              opened_target->kind == PropertyTargetKind::Spawn,
          "OpenSpawnProperties routes Spawn target");
  require(ctrl.handleAction(
              TileStackAction{.kind = TileStackActionKind::DeleteCreature,
                              .item_instance_id = creature_id},
              procCtx()) &&
              !tile->hasCreature() && !doc.undo().empty() &&
              tile->hasCreature(),
          "DeleteCreature removes creature and undoes cleanly");

  const Chunk *chunk = tile->getParentChunk();
  require(chunk && chunk->getSpawnTiles().size() == 1u &&
              ctrl.handleAction(
                  TileStackAction{.kind = TileStackActionKind::DeleteSpawn,
                                  .item_instance_id = spawn_id},
                  procCtx()) &&
              !tile->hasSpawn() && chunk->getSpawnTiles().empty() &&
              !doc.undo().empty() && tile->hasSpawn() &&
              chunk->getSpawnTiles().size() == 1u,
          "DeleteSpawn invalidates chunk spawns and undoes cleanly");

  const Position empty_pos{22, 22, 7};
  map.getOrCreateTile(empty_pos)->setGround(fx.makeItem(100));
  require(ctrl.openForTile(empty_pos, {&dlg, &map, 88, 0u}), "open empty tile");
  step();
  require(dlg.isOpen(), "empty entities/markers tile renders cleanly");

  // Real mouse D&D reorder + double-click Creature/Spawn
  // Stack on pos: [border(0), door(1), sword(2), chair(3)]
  require(ctrl.openForTile(pos, {&dlg, &map, 88, chair_id}), "reopen for D&D");
  step();
  ImGuiWindow *list_win = findWindowContaining("##BrowseFieldList");
  require(list_win != nullptr, "##BrowseFieldList exists");
  const float stride = 38.0f + ImGui::GetStyle().ItemSpacing.y;
  const float row_x = list_win->InnerRect.Min.x + 80.0f;
  const float top = list_win->DC.CursorStartPos.y;
  const float ground_y = top + 19.0f;
  const float border_y = top + stride * 1.0f + 19.0f;
  const float door_upper_y = top + stride * 2.0f + 8.0f;
  const float chair_y = top + stride * 4.0f + 19.0f;
  const float chair_lower_y = top + stride * 4.0f + 30.0f;

  ImGuiIO &io = ImGui::GetIO();
  // Ground refuses drag
  io.AddMousePosEvent(row_x, ground_y);
  step();
  io.AddMouseButtonEvent(0, true);
  step();
  io.AddMousePosEvent(row_x, chair_y);
  step();
  require(ImGui::GetDragDropPayload() == nullptr,
          "dragging Ground row must never start drag-and-drop");
  io.AddMouseButtonEvent(0, false);
  step();

  // Unlocked border drags to index 3 + Undo
  auto dragRow = [&](float from_y, float to_y, bool &saw_payload) {
    io.AddMousePosEvent(row_x, from_y);
    step();
    io.AddMouseButtonEvent(0, true);
    step();
    step();
    io.AddMousePosEvent(row_x, to_y);
    saw_payload = false;
    runImGuiFrame([&]() {
      ctrl.processFrame(procCtx());
      const ImGuiPayload *p = ImGui::GetDragDropPayload();
      saw_payload = (p != nullptr && p->IsDataType(kTileStackDragPayloadType));
    });
    step();
    io.AddMouseButtonEvent(0, false);
    step();
  };

  bool saw_payload = false;
  dragRow(border_y, chair_lower_y, saw_payload);
  require(saw_payload && tile->getItem(3)->getInstanceId() == border_id &&
              !doc.undo().empty() &&
              tile->getItem(0)->getInstanceId() == border_id,
          "dragging unlocked border moves to index 3 and undoes cleanly");

  dragRow(chair_y, door_upper_y, saw_payload);
  require(saw_payload && tile->getItem(1)->getInstanceId() == chair_id &&
              tile->getItem(2)->getInstanceId() == door_id,
          "dropping chair on upper half of door inserts at index 1");

  dragRow(top + stride * 2.0f + 19.0f, top + stride * 4.0f + 30.0f, saw_payload);
  require(tile->getItem(3)->getInstanceId() == chair_id,
          "dropping chair on lower half of sword moves back to index 3");

  // Double-clicking Creature & Spawn rows in bottom section
  ImGuiWindow *ent_win = findWindowContaining("##BrowseFieldEntities");
  require(ent_win != nullptr, "##BrowseFieldEntities exists");
  const float ent_x = ent_win->InnerRect.Min.x + 80.0f;
  opened_target.reset();
  doubleClickScreenPos(step, ent_x, ent_win->DC.CursorStartPos.y + 18.0f);
  require(opened_target.has_value() &&
              opened_target->kind == PropertyTargetKind::Creature &&
              opened_target->instance_id == creature_id,
          "double-clicking Creature row emits OpenCreatureProperties");
  opened_target.reset();
  doubleClickScreenPos(step, ent_x,
                       ent_win->DC.CursorStartPos.y + stride + 18.0f);
  require(opened_target.has_value() &&
              opened_target->kind == PropertyTargetKind::Spawn &&
              opened_target->instance_id == spawn_id,
          "double-clicking Spawn row emits OpenSpawnProperties");
  ctrl.cancel(&dlg);
}

void testLiveContextMenusAndDispatcher() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  BrushRegistry reg;
  reg.setClientDataService(&fx.cd);

  auto gb = std::make_unique<GroundBrush>("grass_ground", 100u, reg);
  gb->addGroundItem(100u, 10u);
  auto *gb_ptr = gb.get();
  reg.addBrush(std::move(gb));

  auto wb = std::make_unique<WallBrush>("stone_wall", 1209u, reg);
  wb->addDoorItem(WallAlign::Horizontal,
                  DoorNode{.type = DoorType::Normal,
                           .alignment = WallAlign::Horizontal,
                           .items = {1209u},
                           .isOpen = false,
                           .isLocked = false});
  wb->addDoorItem(WallAlign::Horizontal,
                  DoorNode{.type = DoorType::Normal,
                           .alignment = WallAlign::Horizontal,
                           .items = {1210u},
                           .isOpen = true,
                           .isLocked = false});
  reg.addBrush(std::move(wb));

  auto db = std::make_unique<DoodadBrush>("sword_doodad", 2376u, reg, true);
  DoodadAlternative d_alt;
  d_alt.addSingleItem({.itemId = 2376u, .chance = 10u});
  db->addAlternative(std::move(d_alt));
  auto *db_ptr = db.get();
  reg.addBrush(std::move(db));

  IBrush *creature_brush =
      reg.upsertCreatureBrush("Dragon Lord", Outfit{}, false);
  require(creature_brush != nullptr, "creature brush registered");

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  MockDocumentSession doc(map, &fx.cd);
  BrushController brush_ctrl;
  brush_ctrl.setBrushRegistry(&reg);
  brush_ctrl.initialize(&map, &doc.getHistoryManager(), &fx.cd);
  AppLogic::CanvasModeCoordinator mode_coord(brush_ctrl, {});

  const Position pos{18, 19, 7}, tp_goal{30, 31, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(fx.makeItem(100));
  tile->addItem(fx.makeItem(1209));
  tile->addItem(fx.makeItem(2376));
  auto tp = fx.makeItem(1387);
  tp->setTeleportDestination(tp_goal);
  tile->addItem(std::move(tp));
  tile->setCreature(std::make_unique<Creature>("Dragon Lord", 60, 2, false));
  tile->setSpawn(std::make_unique<Spawn>(pos, 3));
  map.addWaypoint("East Gate", pos);
  map.addTown(2u, "Carlin", pos);

  uint32_t searched_sid = 0u;
  std::optional<Position> jumped_dest;
  const MapContextActionDispatcher::Context dispatch_ctx{
      .document = &doc, .history = &doc, .session_id = 95,
      .client_data = &fx.cd, .brush_controller = &brush_ctrl,
      .brush_registry = &reg, .mode_coordinator = &mode_coord,
      .on_search_item = [&](uint32_t sid) { searched_sid = sid; },
      .on_jump_to_pos = [&](const Position &p) { jumped_dest = p; },
      .show_notifications = false};

  BrowseFieldDialog dlg;
  BrowseFieldController ctrl;
  auto procCtx = [&]() {
    return BrowseFieldController::ProcessContext{
        .dialog = &dlg, .document = &doc, .history = &doc,
        .client_data = &fx.cd, .brushes = &reg, .mutable_brushes = &reg,
        .brush_controller = &brush_ctrl, .active_session_id = 95,
        .on_context_action =
            [&](const MapContextAction &act) {
              return MapContextActionDispatcher::dispatch(act, dispatch_ctx);
            },
        .show_notifications = false};
  };
  auto step = [&]() { runImGuiFrame([&]() { ctrl.processFrame(procCtx()); }); };

  require(ctrl.openForTile(pos, {&dlg, &map, 95,
                                 tile->getItem(2)->getInstanceId()}),
          "open BrowseFieldDialog");
  step();

  ImGuiWindow *list_w = findWindowContaining("##BrowseFieldList");
  ImGuiWindow *ent_w = findWindowContaining("##BrowseFieldEntities");
  require(list_w && ent_w, "list and entity windows exist");
  const float stride = 38.0f + ImGui::GetStyle().ItemSpacing.y;
  const float rx = list_w->InnerRect.Min.x + 80.0f;
  const float mh = ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;

  // Ground RMB -> Select Ground Brush; Door RMB + Esc keeps dialog open
  ImGuiWindow *gnd_pop =
      openContextPopupAt(step, rx, list_w->DC.CursorStartPos.y + 19.0f);
  require(gnd_pop != nullptr, "ground RMB opens ##RowCtx");
  clickPopupAtY(step, gnd_pop, gnd_pop->DC.CursorStartPos.y + mh * 2.5f + 8.0f);
  require(brush_ctrl.getCurrentBrush() == gb_ptr,
          "clicking Select Ground Brush activates GroundBrush");

  require(openContextPopupAt(step, rx,
                             list_w->DC.CursorStartPos.y + stride + 19.0f) !=
              nullptr,
          "door RMB opens ##RowCtx");
  pressKey(step, ImGuiKey_Escape);
  require(dlg.isOpen() && ctrl.isOpen(),
          "Esc dismissing context popup keeps BrowseFieldDialog open");

  // Creature, Spawn, Waypoint, Town live RMB popups
  const float ex = ent_w->InnerRect.Min.x + 80.0f;
  const float ent_top = ent_w->DC.CursorStartPos.y;
  const float ent_sp = ImGui::GetStyle().ItemSpacing.y;
  const float ent_h = TileEntitiesSection::kEntityRowH;
  const float mkr_h = TileEntitiesSection::kMarkerRowH;

  ImGuiWindow *cr_pop = openContextPopupAt(step, ex, ent_top + ent_h * 0.5f);
  clickPopupAtY(step, cr_pop, cr_pop->DC.CursorStartPos.y + mh * 1.5f);
  require(brush_ctrl.getCurrentBrush() == creature_brush,
          "RMB Select Creature Brush activates CreatureBrush");

  ImGuiWindow *sp_pop =
      openContextPopupAt(step, ex, ent_top + (ent_h + ent_sp) + ent_h * 0.5f);
  clickPopupAtY(step, sp_pop, sp_pop->DC.CursorStartPos.y + mh * 1.5f);
  require(brush_ctrl.getCurrentBrush() == brush_ctrl.getSpawnBrush(),
          "RMB Select Spawn Brush activates SpawnBrush");

  ImGuiWindow *wp_pop = openContextPopupAt(
      step, ex, ent_top + (ent_h + ent_sp) * 2.0f + mkr_h * 0.5f);
  clickPopupAtY(step, wp_pop, wp_pop->DC.CursorStartPos.y + mh * 0.5f);
  require(std::string_view(ImGui::GetClipboardText()) == "East Gate",
          "RMB Copy Name on Waypoint copies waypoint name");

  ImGuiWindow *tn_pop = openContextPopupAt(
      step, ex,
      ent_top + (ent_h + ent_sp) * 2.0f + (mkr_h + ent_sp) + mkr_h * 0.5f);
  clickPopupAtY(step, tn_pop, tn_pop->DC.CursorStartPos.y + mh * 1.5f);
  require(std::string_view(ImGui::GetClipboardText()) == "18, 19, 7",
          "RMB Copy Position on Town copies tile position");

  // Direct dispatcher coverage for Doodad, Find on Map, Go To, CopyText
  const auto doodad_groups = EntityBrushResolver::resolveItemBrushGroups(
      *tile, *tile->getItem(1), false, &reg, &brush_ctrl, false);
  auto dispatchAct = [&](MapContextAction act) {
    return ctrl.handleAction(
        TileStackAction{.kind = TileStackActionKind::MapContext,
                        .context_action = std::move(act)},
        procCtx());
  };
  require(dispatchAct(ContextActions::SelectBrushCandidateAction{
              .selection = doodad_groups.front().candidates.front()}) &&
              brush_ctrl.getCurrentBrush() == db_ptr,
          "Select Doodad Brush activates DoodadBrush");
  require(dispatchAct(ContextActions::SearchItemOnMapAction{.server_id = 2376u}) &&
              searched_sid == 2376u,
          "Find on Map dispatches exact server_id");
  require(dispatchAct(ContextActions::GoToPositionAction{.destination = tp_goal}) &&
              jumped_dest == tp_goal,
          "Go To Destination jumps to teleport destination");
  const std::string expected_pos = UI::formatCopyPosition(pos);
  require(expected_pos == "18, 19, 7" &&
              dispatchAct(ContextActions::CopyTextAction{.text = expected_pos}) &&
              std::string_view(ImGui::GetClipboardText()) == "18, 19, 7",
          "Copy Position matches MapContextMenu formatCopyPosition");
  ctrl.cancel(&dlg);
}

} // namespace

int main() {
  try {
    testControllerVariantActionsAndToolbar();
    testBorderUnlockDragDropAndEntityMarkers();
    testLiveContextMenusAndDispatcher();
    std::cout << "BrowseFieldUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "BrowseFieldUiTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
