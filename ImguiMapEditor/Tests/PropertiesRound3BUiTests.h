#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/DoodadAlternative.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Outfit.h"
#include "Domain/Search/FindItemFilter.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseFieldController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Services/Properties/EntityBrushResolver.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Search/ItemCatalogService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/BrowseFieldDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Map/MapContextMenuHelpers.h"
#include "UI/Widgets/Properties/TileEntitiesSection.h"
#include "UI/Widgets/Properties/TileStackView.h"
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace PropertiesRound3BUiTests {

inline void runAll(PropertiesUiTestSupport::PropertiesTestFixture &fx) {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Presentation;
  using namespace MapEditor::Services::Properties;
  using namespace MapEditor::UI;
  using namespace MapEditor::UI::Properties;
  using PropertiesUiTestSupport::MockDocumentSession;
  using PropertiesUiTestSupport::require;
  using TestHarness::runImGuiFrame;

  auto findWin = [](std::string_view needle) -> ImGuiWindow * {
    ImGuiContext *g = ImGui::GetCurrentContext();
    if (!g) return nullptr;
    for (ImGuiWindow *w : g->Windows) {
      if (w && w->Name &&
          std::string_view(w->Name).find(needle) != std::string_view::npos) {
        return w;
      }
    }
    return nullptr;
  };

  ItemType carpet_t{};
  carpet_t.server_id = 5001;
  carpet_t.client_id = 5001;
  carpet_t.name = "red carpet";
  fx.cd.getItemTypes().push_back(carpet_t);

  ItemType table_t{};
  table_t.server_id = 5002;
  table_t.client_id = 5002;
  table_t.name = "oak table";
  fx.cd.getItemTypes().push_back(table_t);
  fx.cd.rebuildItemIndexes();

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
  auto *wb_ptr = wb.get();
  reg.addBrush(std::move(wb));

  auto db = std::make_unique<DoodadBrush>("sword_doodad", 2376u, reg, true);
  DoodadAlternative d_alt;
  d_alt.addSingleItem({.itemId = 2376u, .chance = 10u});
  db->addAlternative(std::move(d_alt));
  auto *db_ptr = db.get();
  reg.addBrush(std::move(db));

  auto cb = std::make_unique<CarpetBrush>("red_carpet_brush", 5001u, reg);
  cb->addAlignedItem(EdgeType::Center, 5001u, 10u);
  auto *cb_ptr = cb.get();
  reg.addBrush(std::move(cb));

  auto tb = std::make_unique<TableBrush>("oak_table_brush", 5002u, reg);
  tb->addAlignedItem(TableAlign::Alone, 5002u, 10u);
  auto *tb_ptr = tb.get();
  reg.addBrush(std::move(tb));

  IBrush *creature_brush =
      reg.upsertCreatureBrush("Dragon Lord", Outfit{}, false);
  require(creature_brush != nullptr, "Round3B: creature brush registered");

  ChunkedMap bf_map;
  bf_map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  MockDocumentSession bf_doc(bf_map, &fx.cd);

  BrushController brush_ctrl;
  brush_ctrl.setBrushRegistry(&reg);
  brush_ctrl.initialize(&bf_map, &bf_doc.getHistoryManager(), &fx.cd);
  AppLogic::CanvasModeCoordinator mode_coord(brush_ctrl, {});

  const Position bf_pos{18, 19, 7};
  const Position tp_goal{30, 31, 7};
  Tile *bf_tile = bf_map.getOrCreateTile(bf_pos);
  bf_tile->setGround(fx.makeItem(100)); // GroundBrush
  bf_tile->addItem(fx.makeItem(1209));  // WallBrush + DoorBrush
  bf_tile->addItem(fx.makeItem(2376));  // DoodadBrush
  bf_tile->addItem(fx.makeItem(5001));  // CarpetBrush
  bf_tile->addItem(fx.makeItem(5002));  // TableBrush
  auto tp = fx.makeItem(1387);
  tp->setTeleportDestination(tp_goal);
  bf_tile->addItem(std::move(tp));      // Teleport (no brush)
  bf_tile->setCreature(std::make_unique<Creature>("Dragon Lord", 60, 2, false));
  bf_tile->setSpawn(std::make_unique<Spawn>(bf_pos, 3));
  bf_map.addWaypoint("East Gate", bf_pos);
  bf_map.addTown(2u, "Carlin", bf_pos);

  auto hasMode = [](const std::vector<EntityBrushGroup> &groups,
                    BrushPickMode mode, const IBrush *expected = nullptr) {
    for (const auto &g : groups) {
      if (g.mode == mode && !g.candidates.empty()) {
        if (!expected || g.candidates.front().brush == expected) {
          return true;
        }
      }
    }
    return false;
  };

  // 1. Per-item brush resolution matches ONLY brushes belonging to that item
  const auto g_groups = EntityBrushResolver::resolveItemBrushGroups(
      *bf_tile, *bf_tile->getGround(), true, &reg, &brush_ctrl, false);
  require(g_groups.size() == 1u &&
              hasMode(g_groups, BrushPickMode::Ground, gb_ptr),
          "Round3B: Ground row must resolve only GroundBrush");

  const auto door_groups = EntityBrushResolver::resolveItemBrushGroups(
      *bf_tile, *bf_tile->getItem(0), false, &reg, &brush_ctrl, false);
  require(hasMode(door_groups, BrushPickMode::Wall, wb_ptr) &&
              hasMode(door_groups, BrushPickMode::Door,
                      brush_ctrl.getNormalDoorBrush()) &&
              !hasMode(door_groups, BrushPickMode::Ground),
          "Round3B: Door item row must resolve WallBrush + DoorBrush only");

  const auto doodad_groups = EntityBrushResolver::resolveItemBrushGroups(
      *bf_tile, *bf_tile->getItem(1), false, &reg, &brush_ctrl, false);
  require(doodad_groups.size() == 1u &&
              hasMode(doodad_groups, BrushPickMode::Doodad, db_ptr),
          "Round3B: Doodad item row must resolve DoodadBrush only");

  const auto carpet_groups = EntityBrushResolver::resolveItemBrushGroups(
      *bf_tile, *bf_tile->getItem(2), false, &reg, &brush_ctrl, false);
  require(carpet_groups.size() == 1u &&
              hasMode(carpet_groups, BrushPickMode::Carpet, cb_ptr),
          "Round3B: Carpet item row must resolve CarpetBrush only");

  const auto table_groups = EntityBrushResolver::resolveItemBrushGroups(
      *bf_tile, *bf_tile->getItem(3), false, &reg, &brush_ctrl, false);
  require(table_groups.size() == 1u &&
              hasMode(table_groups, BrushPickMode::Table, tb_ptr),
          "Round3B: Table item row must resolve TableBrush only");

  const auto tp_groups = EntityBrushResolver::resolveItemBrushGroups(
      *bf_tile, *bf_tile->getItem(4), false, &reg, &brush_ctrl, false);
  require(tp_groups.empty(),
          "Round3B: Plain teleport item row must have no non-RAW brush groups");

  const auto cr_sel = EntityBrushResolver::resolveCreatureBrushSelection(
      *bf_tile, *bf_tile->getCreature(), &reg, &brush_ctrl);
  require(cr_sel.has_value() && cr_sel->brush == creature_brush,
          "Round3B: Creature row must resolve matching CreatureBrush");

  const auto sp_sel =
      EntityBrushResolver::resolveSpawnBrushSelection(*bf_tile, &reg, &brush_ctrl);
  require(sp_sel.has_value() && sp_sel->brush == brush_ctrl.getSpawnBrush(),
          "Round3B: Spawn row must resolve SpawnBrush");

  // 2. Real right-click popup + end-to-end dispatch via BrowseFieldController -> MapContextActionDispatcher
  uint32_t searched_sid = 0u;
  std::optional<Position> jumped_dest;
  const MapContextActionDispatcher::Context dispatch_ctx{
      .document = &bf_doc,
      .history = &bf_doc,
      .session_id = 95,
      .client_data = &fx.cd,
      .brush_controller = &brush_ctrl,
      .brush_registry = &reg,
      .mode_coordinator = &mode_coord,
      .on_search_item = [&](uint32_t sid) { searched_sid = sid; },
      .on_jump_to_pos = [&](const Position &p) { jumped_dest = p; },
      .show_notifications = false,
  };

  BrowseFieldDialog bf_dlg;
  BrowseFieldController bf_ctrl;
  auto bfProc = [&]() {
    return BrowseFieldController::ProcessContext{
        .dialog = &bf_dlg,
        .document = &bf_doc,
        .history = &bf_doc,
        .client_data = &fx.cd,
        .brushes = &reg,
        .brush_controller = &brush_ctrl,
        .context_dispatch = &dispatch_ctx,
        .active_session_id = 95,
        .show_notifications = false,
    };
  };

  // Wave B: Verify default selection fallback picks topmost stacked item (not ground!)
  // and trimmed 4-icon toolbar (#3: Properties, Move Up, Move Down, Delete)
  require(TileStackView::kToolbarButtonCount == 4,
          "WaveB #3: TileStackView toolbar must contain exactly 4 icon buttons");
  require(bf_ctrl.openForTile(bf_pos, {&bf_dlg, &bf_map, 95, 0u}),
          "WaveB: open BrowseFieldDialog with initial_id=0");
  runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
  require(bf_dlg.getSelectedInstanceId() == bf_tile->getItem(4)->getInstanceId(),
          "WaveB: BrowseFieldDialog default selection must prefer topmost stacked item over ground");

  // Click the 4th toolbar icon button in BrowseFieldDialog -> must be Delete (not Select RAW!)
  ImGuiWindow *bf_win = findWin("Browse Field###BrowseFieldDialog");
  require(bf_win != nullptr, "WaveB: BrowseFieldDialog window exists");
  {
    const float fh = ImGui::GetFrameHeight();
    const float sp_x = ImGui::GetStyle().ItemSpacing.x;
    const float tb_y = bf_win->DC.CursorStartPos.y + ImGui::GetTextLineHeightWithSpacing() +
                       ImGui::GetStyle().ItemSpacing.y + fh * 0.5f;
    const float fourth_btn_x =
        bf_win->InnerRect.Min.x + ImGui::GetStyle().WindowPadding.x +
        (fh + sp_x) * 3.0f + fh * 0.5f;
    ImGuiIO &tb_io = ImGui::GetIO();
    tb_io.AddMousePosEvent(fourth_btn_x, tb_y);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    tb_io.AddMouseButtonEvent(0, true);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    tb_io.AddMouseButtonEvent(0, false);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    require(bf_tile->getItemCount() == 4u,
            "WaveB #3: 4th toolbar button in BrowseFieldDialog must be Delete");
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    require(bf_dlg.getSelectedInstanceId() == bf_tile->getItem(3)->getInstanceId(),
            "WaveB: deleting topmost item must fall back to new topmost stacked item (table)");
    require(!bf_doc.undo().empty() && bf_tile->getItemCount() == 5u,
            "WaveB: Undo must restore item deleted via trimmed 4-icon toolbar");
  }
  bf_ctrl.cancel(&bf_dlg);

  require(bf_ctrl.openForTile(
              bf_pos, {&bf_dlg, &bf_map, 95, bf_tile->getItem(4)->getInstanceId()}),
          "Round3B: open BrowseFieldDialog for context menu dispatch");
  runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });

  ImGuiIO &io = ImGui::GetIO();
  // Verify real right-click popup rendering & emission on Item, Creature, Spawn,
  // Waypoint, and Town rows inside BrowseFieldDialog
  auto openPopupAt = [&](float x, float y) -> ImGuiWindow * {
    io.AddMousePosEvent(x, y);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMouseButtonEvent(1, true);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMouseButtonEvent(1, false);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    ImGuiContext *g = ImGui::GetCurrentContext();
    return (g && !g->OpenPopupStack.empty()) ? g->OpenPopupStack.back().Window
                                             : nullptr;
  };
  auto closeAnyPopup = [&]() {
    io.AddKeyEvent(ImGuiKey_Escape, true);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddKeyEvent(ImGuiKey_Escape, false);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
  };
  auto clickPopupY = [&](ImGuiWindow *popup, float y) {
    const float px = (popup->InnerRect.Min.x + popup->InnerRect.Max.x) * 0.5f;
    io.AddMousePosEvent(px, y);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMouseButtonEvent(0, true);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
    io.AddMouseButtonEvent(0, false);
    runImGuiFrame([&]() { bf_ctrl.processFrame(bfProc()); });
  };

  ImGuiWindow *list_w = findWin("##BrowseFieldList");
  require(list_w != nullptr, "Round3B: ##BrowseFieldList exists");
  const float stride = 38.0f + ImGui::GetStyle().ItemSpacing.y;
  const float rx = list_w->InnerRect.Min.x + 80.0f;
  const float ground_row_y = list_w->DC.CursorStartPos.y + 19.0f;
  const float door_row_y = list_w->DC.CursorStartPos.y + stride * 1.0f + 19.0f;

  // Real right-click on Ground row -> click "Select Ground Brush" inside ##RowCtx
  ImGuiWindow *item_popup = openPopupAt(rx, ground_row_y);
  require(item_popup != nullptr && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId),
          "Round3B: right-clicking Browse Field ground row must open ##RowCtx");
  const float menu_item_h = ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
  // Menu order on Ground row: [0] Properties..., sep, [1] Select RAW, [2] Select Ground Brush
  clickPopupY(item_popup, item_popup->DC.CursorStartPos.y + menu_item_h * 2.5f + 8.0f);
  require(brush_ctrl.getCurrentBrush() == gb_ptr,
          "Round3B: clicking Select Ground Brush in live ##RowCtx must activate GroundBrush");

  // Right-click Door row renders full door/wall/rotate/copy/find menu cleanly;
  // pressing Esc must dismiss ONLY the popup while keeping BrowseFieldDialog open!
  require(openPopupAt(rx, door_row_y) != nullptr,
          "Round3B: right-clicking Browse Field door row must open ##RowCtx");
  closeAnyPopup();
  require(bf_dlg.isOpen() && bf_ctrl.isOpen(),
          "Round3B: pressing Esc to dismiss context popup must keep BrowseFieldDialog open");

  // Right-click Creature, Spawn, Waypoint, and Town rows in ##BrowseFieldEntities
  ImGuiWindow *ent_w = findWin("##BrowseFieldEntities");
  require(ent_w != nullptr, "Round3B: ##BrowseFieldEntities exists");
  const float ex = ent_w->InnerRect.Min.x + 80.0f;
  const float ent_top = ent_w->DC.CursorStartPos.y;
  const float ent_sp = ImGui::GetStyle().ItemSpacing.y;
  const float ent_h = TileEntitiesSection::kEntityRowH;
  const float mkr_h = TileEntitiesSection::kMarkerRowH;
  const float cr_row_y = ent_top + ent_h * 0.5f;
  const float sp_row_y = ent_top + (ent_h + ent_sp) + ent_h * 0.5f;
  const float wp_row_y = ent_top + (ent_h + ent_sp) * 2.0f + mkr_h * 0.5f;
  const float town_row_y =
      ent_top + (ent_h + ent_sp) * 2.0f + (mkr_h + ent_sp) + mkr_h * 0.5f;

  // Click "Select Creature Brush" (2nd item in Creature context menu)
  ImGuiWindow *cr_popup = openPopupAt(ex, cr_row_y);
  require(cr_popup != nullptr, "Round3B: right-clicking Creature row must open popup");
  clickPopupY(cr_popup, cr_popup->DC.CursorStartPos.y + menu_item_h * 1.5f);
  require(brush_ctrl.getCurrentBrush() == creature_brush,
          "Round3B: clicking Select Creature Brush in live popup must activate CreatureBrush");

  // Click "Select Spawn Brush" (2nd item in Spawn context menu)
  ImGuiWindow *sp_popup = openPopupAt(ex, sp_row_y);
  require(sp_popup != nullptr, "Round3B: right-clicking Spawn row must open popup");
  clickPopupY(sp_popup, sp_popup->DC.CursorStartPos.y + menu_item_h * 1.5f);
  require(brush_ctrl.getCurrentBrush() == brush_ctrl.getSpawnBrush(),
          "Round3B: clicking Select Spawn Brush in live popup must activate SpawnBrush");

  // Click "Copy Name" (1st item in Waypoint context menu) -> "East Gate"
  ImGuiWindow *wp_popup = openPopupAt(ex, wp_row_y);
  require(wp_popup != nullptr, "Round3B: right-clicking Waypoint row must open popup");
  clickPopupY(wp_popup, wp_popup->DC.CursorStartPos.y + menu_item_h * 0.5f);
  require(std::string_view(ImGui::GetClipboardText()) == "East Gate",
          "Round3B: clicking Copy Name on Waypoint row must copy waypoint name");

  // Click "Copy Position" (2nd item in Town context menu) -> "18, 19, 7"
  ImGuiWindow *town_popup = openPopupAt(ex, town_row_y);
  require(town_popup != nullptr, "Round3B: right-clicking Town row must open popup");
  clickPopupY(town_popup, town_popup->DC.CursorStartPos.y + menu_item_h * 1.5f);
  require(std::string_view(ImGui::GetClipboardText()) == "18, 19, 7",
          "Round3B: clicking Copy Position on Town row must copy tile position");

  auto dispatchAct = [&](MapContextAction act) {
    return bf_ctrl.handleAction(
        TileStackAction{.kind = TileStackActionKind::MapContext,
                        .context_action = std::move(act)},
        bfProc());
  };

  require(dispatchAct(ContextActions::SelectBrushCandidateAction{
              .selection = g_groups.front().candidates.front()}) &&
              brush_ctrl.getCurrentBrush() == gb_ptr,
          "Round3B: Select Ground Brush must activate GroundBrush");
  require(dispatchAct(ContextActions::SelectBrushCandidateAction{
              .selection = doodad_groups.front().candidates.front()}) &&
              brush_ctrl.getCurrentBrush() == db_ptr,
          "Round3B: Select Doodad Brush must activate DoodadBrush");
  require(dispatchAct(ContextActions::SelectBrushCandidateAction{
              .selection = *cr_sel}) &&
              brush_ctrl.getCurrentBrush() == creature_brush,
          "Round3B: Select Creature Brush must activate CreatureBrush");
  require(dispatchAct(ContextActions::SelectBrushCandidateAction{
              .selection = *sp_sel}) &&
              brush_ctrl.getCurrentBrush() == brush_ctrl.getSpawnBrush(),
          "Round3B: Select Spawn Brush must activate SpawnBrush");
  require(dispatchAct(ContextActions::SearchItemOnMapAction{.server_id = 2376u}) &&
              searched_sid == 2376u,
          "Round3B: Find on Map must dispatch SearchItemOnMapAction with exact server_id");
  require(dispatchAct(ContextActions::GoToPositionAction{.destination = tp_goal}) &&
              jumped_dest == tp_goal,
          "Round3B: Go To Destination must jump to teleport destination");

  require(dispatchAct(ContextActions::CopyTextAction{.text = "Sword"}) &&
              std::string_view(ImGui::GetClipboardText()) == "Sword",
          "Round3B: Copy Name must copy item name to clipboard");
  require(dispatchAct(ContextActions::CopyTextAction{.text = "2376"}) &&
              std::string_view(ImGui::GetClipboardText()) == "2376",
          "Round3B: Copy Server ID must copy server ID to clipboard");
  require(dispatchAct(ContextActions::CopyTextAction{.text = "5001"}) &&
              std::string_view(ImGui::GetClipboardText()) == "5001",
          "Round3B: Copy Client ID must copy client ID to clipboard");
  const std::string expected_pos = UI::formatCopyPosition(bf_pos);
  require(expected_pos == "18, 19, 7" &&
              dispatchAct(ContextActions::CopyTextAction{.text = expected_pos}) &&
              std::string_view(ImGui::GetClipboardText()) == "18, 19, 7",
          "Round3B: Copy Position must match MapContextMenu formatCopyPosition");
  bf_ctrl.cancel(&bf_dlg);

  // 3. FindItemDialog only_pickupables=true filtering + EntityPropertiesController enforcement
  Services::Search::ItemCatalogService catalog;
  UI::Dialogs::FindItemDialog find_dlg;

  Domain::Search::FindItemOpenOptions all_opts{};
  all_opts.window_title = "All Items";
  all_opts.action_set = Domain::Search::FindItemActionSet::ConfirmOnly;
  all_opts.only_pickupables = false;
  all_opts.include_creatures = false;
  find_dlg.open(all_opts);
  runImGuiFrame([&]() {
    (void)find_dlg.render({.client_data = &fx.cd, .catalog_service = &catalog});
  });
  const size_t all_count = find_dlg.filteredResultCount();
  find_dlg.close();

  Domain::Search::FindItemOpenOptions pick_opts{};
  pick_opts.window_title = "Add Item to Container";
  pick_opts.action_set = Domain::Search::FindItemActionSet::ConfirmOnly;
  pick_opts.only_pickupables = true;
  pick_opts.include_creatures = false;
  find_dlg.open(pick_opts);
  runImGuiFrame([&]() {
    (void)find_dlg.render({.client_data = &fx.cd, .catalog_service = &catalog});
  });
  const size_t pick_count = find_dlg.filteredResultCount();
  require(all_count > pick_count && pick_count > 0u,
          "Round3B: only_pickupables=true must exclude non-pickupable items in FindItemDialog");
  for (const size_t idx : find_dlg.filteredIndices()) {
    const auto &entry = catalog.entries()[idx];
    const ItemType *it = fx.cd.getItemTypeByServerId(entry.server_id);
    require(!entry.is_creature && it != nullptr && it->isPickupable(),
            "Round3B: every entry returned under only_pickupables=true must have ItemFlag::Pickupable");
  }
  find_dlg.close();

  const Position c_pos{10, 10, 7};
  Tile *c_tile = bf_map.getOrCreateTile(c_pos);
  c_tile->setGround(fx.makeItem(100));
  c_tile->addItem(fx.makeItem(1988)); // Backpack
  const uint64_t bp_id = c_tile->getItem(0)->getInstanceId();

  EntityPropertiesWindow ep_win;
  ConfirmationDialog ep_confirm;
  EntityPropertiesController ep_ctrl;
  auto epProc = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &ep_win,
        .confirm_dialog = &ep_confirm,
        .find_item_dialog = &find_dlg,
        .document = &bf_doc,
        .history = &bf_doc,
        .client_data = &fx.cd,
        .brushes = &reg,
        .active_session_id = 96,
        .show_notifications = false,
    };
  };

  require(ep_ctrl.openForTarget(
              {PropertyTargetKind::Item, c_pos, bp_id},
              {.window = &ep_win,
               .confirm_dialog = &ep_confirm,
               .find_item_dialog = &find_dlg,
               .map = &bf_map,
               .client_data = &fx.cd,
               .brushes = &reg,
               .session_id = 96,
               .map_mutation_epoch = bf_doc.getMapMutationEpoch(),
               .show_notifications = false}),
          "Round3B: open container in EntityPropertiesController");
  ep_ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::AddAtSlot, 0, 0}},
      epProc());
  require(find_dlg.isOpen() && find_dlg.openOptions().only_pickupables &&
              find_dlg.openOptions().window_title == "Add Item to Container",
          "Round3B: modal container AddAtSlot must open FindItemDialog with only_pickupables=true");
  find_dlg.close();

  require(ep_ctrl.handleFindItemResult(
              UI::Dialogs::ConfirmItemAction{.is_creature = false,
                                             .server_id = 1387,
                                             .display_name = "magic forcefield"},
              epProc()) &&
              ep_ctrl.getContainerSession().getWorkingRoot()->getContainerItems().empty(),
          "Round3B: EntityPropertiesController must reject non-pickupable item in modal container");

  ep_ctrl.handleWindowAction(
      {.container_action = {ContainerGridActionKind::AddAtSlot, 0, 0}},
      epProc());
  find_dlg.close();
  require(ep_ctrl.handleFindItemResult(
              UI::Dialogs::ConfirmItemAction{.is_creature = false,
                                             .server_id = 2376,
                                             .display_name = "Sword"},
              epProc()) &&
              ep_ctrl.getContainerSession().getWorkingRoot()->getContainerItems().size() == 1u,
          "Round3B: EntityPropertiesController must accept pickupable item in modal container");
  ep_ctrl.cancel(&ep_win, &ep_confirm, &find_dlg);

  ep_ctrl.requestDirectContainerItemPick(
      {.session_id = 96, .pos = c_pos, .container_instance_id = bp_id},
      &find_dlg);
  require(find_dlg.isOpen() && find_dlg.openOptions().only_pickupables,
          "Round3B: direct container pick must set only_pickupables=true");
  find_dlg.close();
  require(ep_ctrl.handleFindItemResult(
              UI::Dialogs::ConfirmItemAction{.is_creature = false,
                                             .server_id = 1387,
                                             .display_name = "magic forcefield"},
              epProc()) &&
              c_tile->getItem(0)->getContainerItems().empty(),
          "Round3B: direct container pick must reject non-pickupable item cleanly");
}

} // namespace PropertiesRound3BUiTests
