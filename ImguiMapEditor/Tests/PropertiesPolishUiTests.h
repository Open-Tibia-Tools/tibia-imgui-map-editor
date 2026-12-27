#pragma once

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseFieldController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Services/Properties/PropertyTypes.h"
#include "Tests/PropertiesRound3UiTests.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/BrowseFieldDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include "UI/Widgets/Properties/TileStackTypes.h"
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace PropertiesPolishUiTests {

inline void runAll() {
  using namespace MapEditor;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Presentation;
  using namespace MapEditor::Services::Properties;
  using namespace MapEditor::UI;
  using namespace MapEditor::UI::Properties;
  using PropertiesUiTestSupport::MockDocumentSession;
  using PropertiesUiTestSupport::PropertiesTestFixture;
  using PropertiesUiTestSupport::require;
  using TestHarness::runImGuiFrame;
  using TestHarness::ScopedHeadlessImGui;

  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  PropertiesTestFixture fx;
  {
    ItemType pod;
    pod.server_id = 35973;
    pod.client_id = 35973;
    pod.name = "podium of vigour";
    pod.item_type = ItemTypeEnum::Podium;
    fx.cd.getItemTypes().push_back(std::move(pod));
    ItemType sc;
    sc.server_id = 34082;
    sc.client_id = 34082;
    sc.name = "soulcutter";
    sc.weapon_type = WeaponType::Sword;
    sc.classification = 4;
    fx.cd.getItemTypes().push_back(std::move(sc));
    ItemType book;
    book.server_id = 1950;
    book.client_id = 1950;
    book.name = "book";
    book.flags = ItemFlag::CanReadText | ItemFlag::CanWriteText | ItemFlag::Pickupable;
    book.maxTextLen = 512;
    fx.cd.getItemTypes().push_back(std::move(book));
    fx.cd.rebuildItemIndexes();
  }

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos{10, 10, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(fx.makeItem(100));
  tile->addItem(fx.makeItem(1650));    // Rotatable chair (1650 <-> 1651)
  tile->addItem(fx.makeItem(2148, 5)); // Stackable gold coin (Count presets)
  tile->addItem(fx.makeItem(35973));   // Podium (3-column layout)
  tile->addItem(fx.makeItem(34082));   // Soulcutter (Forge Classification + Tier)
  tile->addItem(fx.makeItem(1950));    // Book (word-wrap text + status, maxTextLen=512)
  tile->setCreature(std::make_unique<Creature>("Demon", 60, 2, false));

  EntityPropertiesWindow win;
  ConfirmationDialog confirm;
  EntityPropertiesController ctrl;
  auto openTgt = [&](PropertyTarget t) {
    return ctrl.openForTarget(
        t, {.window = &win, .confirm_dialog = &confirm, .map = &map,
            .client_data = &fx.cd, .brushes = &fx.brushes, .session_id = 77,
            .map_mutation_epoch = doc.getMapMutationEpoch(),
            .show_notifications = false});
  };
  auto procCtx = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win, .confirm_dialog = &confirm, .document = &doc,
        .history = &doc, .client_data = &fx.cd, .brushes = &fx.brushes,
        .active_session_id = 77, .show_notifications = false};
  };

  // 1. Hover-only tooltip check: keyboard-focused input with mouse at (0,0) must NOT report hover
  bool hovered_on_focus_only = true;
  ImGui::GetIO().AddMousePosEvent(0.0f, 0.0f);
  runImGuiFrame([&]() {
    ImGui::SetNextWindowPos(ImVec2(200.0f, 200.0f));
    ImGui::Begin("##TooltipHoverTest");
    int32_t v = 0;
    (void)inputIntRange("##FocusedAid", v, 0, 65535, PropertyCommitMode::Buffered,
                        {.tooltip = "Script identifier", .request_focus = true});
    hovered_on_focus_only =
        isLastItemHoveredByMouse(ImGuiHoveredFlags_AllowWhenDisabled);
    ImGui::End();
  });
  require(!hovered_on_focus_only,
          "Polish: keyboard-focused input must never trigger hover-only tooltip when mouse is away");

  // 2. Rotate-to visual picker commit + undo via EntityPropertiesController
  require(openTgt({PropertyTargetKind::Item, pos, tile->getItem(0)->getInstanceId()}),
          "Polish: open rotatable chair");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  require(ctrl.getItemEdit().server_id == 1650u,
          "Polish: chair server_id initialized");
  ctrl.getItemEditMutable().server_id = 1651u;
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(0)->getServerId() == 1651u &&
              tile->getItem(0)->getType()->name == "wooden chair east",
          "Polish: Rotate-to commit must update server_id and type");
  require(!doc.undo().empty() && tile->getItem(0)->getServerId() == 1650u,
          "Polish: Undo must restore original chair orientation");

  // 3. Stackable Count InputInt + live header preview + commit (1..100 presets removed per #4)
  require(openTgt({PropertyTargetKind::Item, pos, tile->getItem(1)->getInstanceId()}),
          "Polish: open stackable coin");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.getItemEditMutable().count = 50;
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(1)->getCount() == 50u,
          "Polish: stackable Count edit must commit cleanly");

  // 4. 3-column Podium + Soulcutter Forge Tier + Word-wrap Text + 4-dir Creature
  require(openTgt({PropertyTargetKind::Item, pos, tile->getItem(2)->getInstanceId()}),
          "Polish: open 3-column Podium");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.handleWindowAction({.cancel_requested = true}, procCtx());

  require(openTgt({PropertyTargetKind::Item, pos, tile->getItem(3)->getInstanceId()}),
          "Polish: open soulcutter (OTBM v4)");
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.getItemEditMutable().tier = 3;
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(3)->getTier() == 3u,
          "Polish: soulcutter tier must commit on OTBM v4");

  require(openTgt({PropertyTargetKind::Item, pos, tile->getItem(4)->getInstanceId()}),
          "Polish: open Letter");
  const std::string long_text =
      "A very long single paragraph without explicit line breaks that wraps cleanly inside the viewport.\nSecond line preserved.";
  ctrl.getItemEditMutable().text = long_text;
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getItem(4)->getText() == long_text,
          "Polish: word-wrapped multiline text must preserve exact newlines verbatim");

  require(openTgt({PropertyTargetKind::Creature, pos,
                   tile->getCreature()->getInstanceId()}),
          "Polish: open Creature");
  for (int d = 0; d < 4; ++d) {
    ctrl.getCreatureEditMutable().direction = d;
    runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  }
  ctrl.handleWindowAction({.commit_requested = true}, procCtx());
  require(!ctrl.isOpen() && tile->getCreature()->direction == 3,
          "Polish: Creature 4-direction selection must commit cleanly");

  // 5. UX Polish Round 2: Browse Field border lock, drag-move reorder & bottom entities/markers
  {
    ItemType border_type;
    border_type.server_id = 4542;
    border_type.client_id = 4542;
    border_type.name = "grass border";
    border_type.flags = ItemFlag::AlwaysOnBottom;
    border_type.always_on_top_order = 1;
    fx.cd.getItemTypes().push_back(std::move(border_type));
    fx.cd.rebuildItemIndexes();

    ChunkedMap bf_map;
    bf_map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
    bf_map.setFormatProfile(MapFormatProfile{
        .otbm_version = 4, .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
    MockDocumentSession bf_doc(bf_map, &fx.cd);

    const Position bf_pos{12, 12, 7};
    Tile *bf_tile = bf_map.getOrCreateTile(bf_pos);
    bf_tile->setGround(fx.makeItem(100));
    bf_tile->addItem(fx.makeItem(4542)); // idx 0: border
    bf_tile->addItem(fx.makeItem(1650)); // idx 1: chair
    bf_tile->addItem(fx.makeItem(1209)); // idx 2: door
    bf_tile->addItem(fx.makeItem(2376)); // idx 3: sword
    bf_tile->setCreature(std::make_unique<Creature>("Dragon Lord", 90, 1, false));
    bf_tile->setSpawn(std::make_unique<Spawn>(bf_pos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));
    bf_map.addWaypoint("North Gate", bf_pos);
    bf_map.addTown(1u, "Thais", bf_pos);

    const uint64_t border_id = bf_tile->getItem(0)->getInstanceId();
    const uint64_t chair_id = bf_tile->getItem(1)->getInstanceId();
    const uint64_t door_id = bf_tile->getItem(2)->getInstanceId();
    const uint64_t sword_id = bf_tile->getItem(3)->getInstanceId();
    const uint64_t creature_id = bf_tile->getCreature()->getInstanceId();
    const uint64_t spawn_id = bf_tile->getSpawn()->getInstanceId();

    BrowseFieldDialog bf_dlg;
    BrowseFieldController bf_ctrl;
    std::optional<PropertyTarget> opened_target;

    auto bfProc = [&]() {
      return BrowseFieldController::ProcessContext{
          .dialog = &bf_dlg,
          .document = &bf_doc,
          .history = &bf_doc,
          .client_data = &fx.cd,
          .brushes = &fx.brushes,
          .active_session_id = 88,
          .on_open_properties =
              [&](const PropertyTarget &t) { opened_target = t; },
          .show_notifications = false,
      };
    };

    require(bf_ctrl.openForTile(bf_pos, {&bf_dlg, &bf_map, 88, border_id}),
            "Round2: open BrowseFieldDialog with border selected");

    // Verify both Dark and Light theme renders cleanly with Creature + Spawn + Waypoint + Town
    // Round 3B: border row keeps subtle border visual detection while UNLOCKING reorder!
    ApplyDocumentDarkTheme();
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    require(bf_dlg.isOpen() && bf_dlg.isSelectedRowBorder() &&
                !bf_dlg.canMoveSelectedUp() && bf_dlg.canMoveSelectedDown(),
            "Round3B: border row at index 0 must keep border tag while enabling Move Down");

    ApplyDocumentLightTheme();
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });

    // Ground stays immovable; border CAN move freely via MoveDown & MoveItemToIndex
    bf_dlg.setSelectedInstanceId(bf_tile->getGround()->getInstanceId());
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    require(!bf_dlg.canMoveSelectedUp() && !bf_dlg.canMoveSelectedDown(),
            "Round3B: Ground row must remain immovable");

    bf_dlg.setSelectedInstanceId(border_id);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    require(bf_ctrl.handleAction(
                TileStackAction{TileStackActionKind::MoveDown, border_id, 0u, false, 4542u},
                bfProc()) &&
                bf_tile->getItem(0)->getInstanceId() == chair_id &&
                bf_tile->getItem(1)->getInstanceId() == border_id,
            "Round3B: MoveDown on border row must succeed");
    require(!bf_doc.undo().empty() &&
                bf_tile->getItem(0)->getInstanceId() == border_id,
            "Round3B: Undo must revert MoveDown on border row");

    // Item immediately after border CAN move up past border (idx 1 -> idx 0)
    bf_dlg.setSelectedInstanceId(chair_id);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    require(!bf_dlg.isSelectedRowBorder() && bf_dlg.canMoveSelectedUp() &&
                bf_dlg.canMoveSelectedDown(),
            "Round3B: item below border must enable both Move Up and Move Down");
    require(bf_ctrl.handleAction(
                TileStackAction{TileStackActionKind::MoveUp, chair_id, 1u, false, 1650u},
                bfProc()) &&
                bf_tile->getItem(0)->getInstanceId() == chair_id &&
                bf_tile->getItem(1)->getInstanceId() == border_id &&
                !bf_doc.undo().empty() &&
                bf_tile->getItem(0)->getInstanceId() == border_id,
            "Round3B: MoveUp past border must succeed and undo cleanly");

    // Drag-drop MoveItemToIndex reorders freely across borders + 1-step Undo/Redo
    require(bf_ctrl.handleAction(
                TileStackAction{.kind = TileStackActionKind::MoveItemToIndex,
                                .item_instance_id = sword_id,
                                .stack_index = 3u,
                                .target_stack_index = 1u},
                bfProc()) &&
                bf_tile->getItem(0)->getInstanceId() == border_id &&
                bf_tile->getItem(1)->getInstanceId() == sword_id &&
                bf_tile->getItem(2)->getInstanceId() == chair_id &&
                bf_tile->getItem(3)->getInstanceId() == door_id,
            "Round3B: MoveItemToIndex must reorder item cleanly");
    require(!bf_doc.undo().empty() &&
                bf_tile->getItem(1)->getInstanceId() == chair_id &&
                bf_tile->getItem(3)->getInstanceId() == sword_id,
            "Round3B: 1-step Undo must revert Browse Field drag reorder");
    require(!bf_doc.redo().empty() &&
                bf_tile->getItem(1)->getInstanceId() == sword_id,
            "Round3B: Redo must re-apply Browse Field drag reorder");

    // Dropping an item onto target index 0 now moves all the way to index 0 (past border!)
    require(bf_ctrl.handleAction(
                TileStackAction{.kind = TileStackActionKind::MoveItemToIndex,
                                .item_instance_id = door_id,
                                .stack_index = 3u,
                                .target_stack_index = 0u},
                bfProc()) &&
                bf_tile->getItem(0)->getInstanceId() == door_id &&
                bf_tile->getItem(1)->getInstanceId() == border_id,
            "Round3B: MoveItemToIndex to index 0 must move item past border to index 0");
    // Move border back to index 0 so downstream assertions start from [border, door, sword, chair]
    require(bf_ctrl.handleAction(
                TileStackAction{.kind = TileStackActionKind::MoveItemToIndex,
                                .item_instance_id = border_id,
                                .stack_index = 1u,
                                .target_stack_index = 0u},
                bfProc()) &&
                bf_tile->getItem(0)->getInstanceId() == border_id &&
                bf_tile->getItem(1)->getInstanceId() == door_id,
            "Round3B: border row must move back to index 0 via MoveItemToIndex");

    // Border item Properties and Delete stay 100% enabled
    opened_target.reset();
    require(bf_ctrl.handleAction(
                TileStackAction{TileStackActionKind::OpenProperties, border_id, 0u, false, 4542u},
                bfProc()) &&
                opened_target.has_value() &&
                opened_target->kind == PropertyTargetKind::Item &&
                opened_target->instance_id == border_id,
            "Round2: OpenProperties on border item must succeed");
    require(bf_ctrl.handleAction(
                TileStackAction{TileStackActionKind::Delete, border_id, 0u, false, 4542u},
                bfProc()) &&
                bf_tile->getItemCount() == 3u,
            "Round2: Delete on border item must remain enabled");
    require(!bf_doc.undo().empty() && bf_tile->getItemCount() == 4u &&
                bf_tile->getItem(0)->getInstanceId() == border_id,
            "Round2: Undo must restore deleted border item");

    // Bottom section actions: Creature & Spawn OpenProperties + undoable Delete
    opened_target.reset();
    require(bf_ctrl.handleAction(
                TileStackAction{.kind = TileStackActionKind::OpenCreatureProperties,
                                .item_instance_id = creature_id},
                bfProc()) &&
                opened_target.has_value() &&
                opened_target->kind == PropertyTargetKind::Creature &&
                opened_target->instance_id == creature_id,
            "Round2: OpenCreatureProperties must route Creature target");

    opened_target.reset();
    require(bf_ctrl.handleAction(
                TileStackAction{.kind = TileStackActionKind::OpenSpawnProperties,
                                .item_instance_id = spawn_id},
                bfProc()) &&
                opened_target.has_value() &&
                opened_target->kind == PropertyTargetKind::Spawn &&
                opened_target->instance_id == spawn_id,
            "Round2: OpenSpawnProperties must route Spawn target");

    require(bf_ctrl.handleAction(
                TileStackAction{.kind = TileStackActionKind::DeleteCreature,
                                .item_instance_id = creature_id},
                bfProc()) &&
                !bf_tile->hasCreature(),
            "Round2: DeleteCreature must remove creature");
    require(!bf_doc.undo().empty() && bf_tile->hasCreature() &&
                bf_tile->getCreature()->name == "Dragon Lord",
            "Round2: Undo must restore creature deleted from Browse Field");

    const Chunk *bf_chunk = bf_tile->getParentChunk();
    require(bf_chunk != nullptr && bf_chunk->getSpawnTiles().size() == 1u,
            "Round2: spawn tile cached before Browse Field delete");
    require(bf_ctrl.handleAction(
                TileStackAction{.kind = TileStackActionKind::DeleteSpawn,
                                .item_instance_id = spawn_id},
                bfProc()) &&
                !bf_tile->hasSpawn() && bf_chunk->getSpawnTiles().empty(),
            "Round2: DeleteSpawn must remove spawn and invalidate chunk spawns");
    require(!bf_doc.undo().empty() && bf_tile->hasSpawn() &&
                bf_chunk->getSpawnTiles().size() == 1u,
            "Round2: Undo must restore spawn deleted from Browse Field");

    // Empty-entities tile renders cleanly ("No creature, spawn, waypoint, or town on this tile")
    const Position empty_pos{22, 22, 7};
    Tile *empty_tile = bf_map.getOrCreateTile(empty_pos);
    empty_tile->setGround(fx.makeItem(100));
    require(bf_ctrl.openForTile(empty_pos, {&bf_dlg, &bf_map, 88, 0u}),
            "Round2: open BrowseFieldDialog on tile with no entities/markers");
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    require(bf_dlg.isOpen() && bf_ctrl.isOpen(),
            "Round2: empty entities/markers section must render cleanly");

    // Real headless mouse drag-and-drop & border drag rejection on bf_pos
    // Current stack on bf_pos: [border(0), door(1), sword(2), chair(3)]
    require(bf_ctrl.openForTile(bf_pos, {&bf_dlg, &bf_map, 88, chair_id}),
            "Round2: reopen BrowseFieldDialog for mouse D&D test");
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });

    auto findChildWin = [](std::string_view needle) -> ImGuiWindow * {
      ImGuiContext *g = ImGui::GetCurrentContext();
      if (!g) return nullptr;
      for (ImGuiWindow *w : g->Windows) {
        if (w && w->Name && std::string_view(w->Name).find(needle) != std::string_view::npos) {
          return w;
        }
      }
      return nullptr;
    };

    ImGuiWindow *list_win = findChildWin("##BrowseFieldList");
    require(list_win != nullptr, "Round2: ##BrowseFieldList child window must exist");
    const float stride = 38.0f + ImGui::GetStyle().ItemSpacing.y;
    const float row_x = list_win->InnerRect.Min.x + 80.0f;
    const float list_top = list_win->DC.CursorStartPos.y;
    // Row 0 = ground, Row 1 = border(idx 0), Row 2 = door(idx 1), Row 3 = sword(idx 2), Row 4 = chair(idx 3)
    const float ground_y = list_top + 19.0f;
    const float border_y = list_top + stride * 1.0f + 19.0f;
    const float door_upper_y = list_top + stride * 2.0f + 8.0f;
    const float chair_y = list_top + stride * 4.0f + 19.0f;
    const float chair_lower_y = list_top + stride * 4.0f + 30.0f;

    ImGuiIO &io = ImGui::GetIO();
    // 1) Attempting to drag Ground row must NOT activate TME_BROWSE_FIELD_ITEM drag payload
    io.AddMousePosEvent(row_x, ground_y);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMouseButtonEvent(0, true);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMousePosEvent(row_x, chair_y);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    require(ImGui::GetDragDropPayload() == nullptr,
            "Round3B: dragging the Ground row must never start drag-and-drop");
    io.AddMouseButtonEvent(0, false);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });

    // 1b) Dragging an UNLOCKED border row (row 1, idx 0) onto lower half of chair (row 4, idx 3)
    //     must activate drag payload and move border to idx 3, then Undo restores it!
    io.AddMousePosEvent(row_x, border_y);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMouseButtonEvent(0, true);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMousePosEvent(row_x, chair_lower_y);
    bool saw_border_drag = false;
    runImGuiFrame([&]() {
      bf_ctrl.processFrame(bfProc());
      const ImGuiPayload *p = ImGui::GetDragDropPayload();
      saw_border_drag =
          (p != nullptr && p->IsDataType(kTileStackDragPayloadType));
    });
    require(saw_border_drag,
            "Round3B: dragging an unlocked border row must activate TME_TILE_STACK_ITEM drag payload");
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMouseButtonEvent(0, false);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    require(bf_tile->getItem(3)->getInstanceId() == border_id,
            "Round3B: dropping unlocked border row on lower half of chair must move border to index 3");
    require(!bf_doc.undo().empty() &&
                bf_tile->getItem(0)->getInstanceId() == border_id,
            "Round3B: Undo must restore dragged border row back to index 0");

    // 2) Dragging movable chair (row 4, idx 3) onto upper half of door (row 2, idx 1)
    //    must engage press-hold lift, bubble card, drop bar, and reorder to idx 1!
    io.AddMousePosEvent(row_x, chair_y);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMouseButtonEvent(0, true);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); }); // Press-hold lift frame
    io.AddMousePosEvent(row_x, door_upper_y);
    bool saw_drag_payload = false;
    runImGuiFrame([&]() {
      bf_ctrl.processFrame(bfProc());
      const ImGuiPayload *p = ImGui::GetDragDropPayload();
      saw_drag_payload =
          (p != nullptr && p->IsDataType(kTileStackDragPayloadType));
    });
    require(saw_drag_payload,
            "Round2: dragging movable row must activate TME_TILE_STACK_ITEM drag source & bubble");
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); }); // Hover target + insertion bar
    io.AddMouseButtonEvent(0, false);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    require(bf_tile->getItem(0)->getInstanceId() == border_id &&
                bf_tile->getItem(1)->getInstanceId() == chair_id &&
                bf_tile->getItem(2)->getInstanceId() == door_id &&
                bf_tile->getItem(3)->getInstanceId() == sword_id,
            "Round2: dropping chair on upper half of door must insert chair at index 1");

    // 2b) Dragging chair (row 2, idx 1) downward onto lower half of sword (row 4, idx 3)
    const float chair_at_1_y = list_top + stride * 2.0f + 19.0f;
    const float sword_lower_y = list_top + stride * 4.0f + 30.0f;
    io.AddMousePosEvent(row_x, chair_at_1_y);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMouseButtonEvent(0, true);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMousePosEvent(row_x, sword_lower_y);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMouseButtonEvent(0, false);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    require(bf_tile->getItem(0)->getInstanceId() == border_id &&
                bf_tile->getItem(1)->getInstanceId() == door_id &&
                bf_tile->getItem(2)->getInstanceId() == sword_id &&
                bf_tile->getItem(3)->getInstanceId() == chair_id,
            "Round2: dropping chair on lower half of sword must move chair to index 3");

    // 3) Double-clicking Creature & Spawn rows in bottom "Tile Entities & Markers" section
    ImGuiWindow *ent_win = findChildWin("##BrowseFieldEntities");
    require(ent_win != nullptr, "Round2: ##BrowseFieldEntities child window must exist");
    const float ent_x = ent_win->InnerRect.Min.x + 80.0f;
    const float creature_row_y = ent_win->DC.CursorStartPos.y + 18.0f;
    const float spawn_row_y = ent_win->DC.CursorStartPos.y + stride + 18.0f;
    auto doubleClickAt = [&](float x, float y) {
      io.AddMousePosEvent(x, y);
      runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
      io.AddMouseButtonEvent(0, true);
      runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
      io.AddMouseButtonEvent(0, false);
      runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
      io.AddMouseButtonEvent(0, true);
      runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
      io.AddMouseButtonEvent(0, false);
      runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    };

    opened_target.reset();
    doubleClickAt(ent_x, creature_row_y);
    require(opened_target.has_value() &&
                opened_target->kind == PropertyTargetKind::Creature &&
                opened_target->instance_id == creature_id,
            "Round2: double-clicking Creature row in bottom section must emit OpenCreatureProperties");

    opened_target.reset();
    doubleClickAt(ent_x, spawn_row_y);
    require(opened_target.has_value() &&
                opened_target->kind == PropertyTargetKind::Spawn &&
                opened_target->instance_id == spawn_id,
            "Round2: double-clicking Spawn row in bottom section must emit OpenSpawnProperties");

    bf_ctrl.cancel(&bf_dlg);
  }

  // 6. UX Polish Round 3A: Spawn 2-col creature jump, batch spawn time & Cancel,
  //    plus Teleport 15x11 Game/Minimap tabs, Pick/Go-To buttons & Pick Overlay
  PropertiesRound3UiTests::runAll(fx);
}

} // namespace PropertiesPolishUiTests
