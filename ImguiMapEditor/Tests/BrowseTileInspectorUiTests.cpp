#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Outfit.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseTileController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/Dialogs/EntityPropertyEditModel.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Services/AppSettings.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/ViewSettings.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Widgets/Properties/TileEntitiesSection.h"
#include "UI/Widgets/Properties/TileStackVisuals.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "UI/Windows/BrowseTile/TileEntityInspector.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using MapEditor::Domain::Selection::SelectionEntry;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::UI;
using namespace MapEditor::UI::Properties;
using PropertiesUiTestSupport::clickPopupAtY;
using PropertiesUiTestSupport::clickScreenPos;
using PropertiesUiTestSupport::findWindowByLeaf;
using PropertiesUiTestSupport::MockDocumentSession;
using PropertiesUiTestSupport::openContextPopupAt;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

void testSelectionSyncPpmInlineControlsAndContainerQuickAdd() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;

  BrushRegistry reg;
  reg.setClientDataService(&fx.cd);
  auto gb = std::make_unique<GroundBrush>("grass_ground", 100u, reg);
  gb->addGroundItem(100u, 10u);
  auto *gb_ptr = gb.get();
  reg.addBrush(std::move(gb));

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  MockDocumentSession doc(map, &fx.cd);
  BrushController brush_ctrl;
  brush_ctrl.setBrushRegistry(&reg);
  brush_ctrl.initialize(&map, &doc.getHistoryManager(), &fx.cd);
  AppLogic::CanvasModeCoordinator mode_coord(brush_ctrl, {});

  // Tile 1: Backpack (coin + nested bag) + stacked sword + Waypoint + Town
  const Position bp_pos{12, 10, 7};
  Tile *bp_tile = map.getOrCreateTile(bp_pos);
  bp_tile->setGround(fx.makeItem(100));
  auto bp_item = fx.makeItem(1988);
  Item *bp_ptr = bp_item.get();
  bp_tile->addItem(std::move(bp_item));
  bp_tile->addContainerItem(*bp_ptr, fx.makeItem(2148, 50));
  auto nested_bag = fx.makeItem(1987);
  Item *nested_bag_ptr = nested_bag.get();
  bp_tile->addContainerItem(*bp_ptr, std::move(nested_bag));
  bp_tile->addContainerItem(*nested_bag_ptr, fx.makeItem(2376));
  bp_tile->addItem(fx.makeItem(2376));
  map.addWaypoint("Showcase Center", bp_pos);
  map.addTown(1u, "Thais", bp_pos);
  const uint64_t bp_gnd_id = bp_tile->getGround()->getInstanceId();
  const uint64_t bp_id = bp_tile->getItem(0)->getInstanceId();
  const uint64_t bp_child0_id = bp_ptr->getContainerItems()[0]->getInstanceId();
  const uint64_t bp_bag_id = bp_ptr->getContainerItems()[1]->getInstanceId();
  const uint64_t bp_sword_id = bp_tile->getItem(1)->getInstanceId();

  // Tile 2: Rotatable chair + topmost sword
  const Position rot_pos{22, 10, 7};
  Tile *rot_tile = map.getOrCreateTile(rot_pos);
  rot_tile->setGround(fx.makeItem(100));
  rot_tile->addItem(fx.makeItem(1650));
  rot_tile->addItem(fx.makeItem(2376));
  const uint64_t chair_id = rot_tile->getItem(0)->getInstanceId();
  const uint64_t rot_sword_id = rot_tile->getItem(1)->getInstanceId();

  // Tile 3: Valid Teleport, Unset Teleport, Empty Bag, Full Bag, Creature/Spawn
  const Position tp_pos{30, 30, 7}, tp_dest{12, 10, 7}, tp_unset_pos{31, 30, 7};
  Tile *tp_tile = map.getOrCreateTile(tp_pos);
  tp_tile->setGround(fx.makeItem(100));
  auto tp = fx.makeItem(1387);
  tp->setTeleportDestination(tp_dest);
  tp_tile->addItem(std::move(tp));
  const uint64_t tp_id = tp_tile->getItem(0)->getInstanceId();

  Tile *tp_unset_tile = map.getOrCreateTile(tp_unset_pos);
  tp_unset_tile->setGround(fx.makeItem(100));
  tp_unset_tile->addItem(fx.makeItem(1387));

  const Position bag_pos{32, 30, 7}, full_bag_pos{33, 30, 7}, cr_pos{34, 30, 7};
  Tile *bag_tile = map.getOrCreateTile(bag_pos);
  bag_tile->setGround(fx.makeItem(100));
  bag_tile->addItem(fx.makeItem(1987));
  const uint64_t empty_bag_id = bag_tile->getItem(0)->getInstanceId();

  Tile *full_bag_tile = map.getOrCreateTile(full_bag_pos);
  full_bag_tile->setGround(fx.makeItem(100));
  auto full_bag = fx.makeItem(1987);
  Item *full_bag_ptr = full_bag.get();
  full_bag_tile->addItem(std::move(full_bag));
  for (int k = 0; k < 8; ++k) {
    full_bag_tile->addContainerItem(*full_bag_ptr, fx.makeItem(2376));
  }

  Tile *cr_tile = map.getOrCreateTile(cr_pos);
  cr_tile->setGround(fx.makeItem(100));
  cr_tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  cr_tile->setSpawn(std::make_unique<Spawn>(cr_pos, 3));
  const uint64_t cr_id = cr_tile->getCreature()->getInstanceId();
  const uint64_t sp_id = cr_tile->getSpawn()->getInstanceId();

  Services::AppSettings app_settings;
  Services::ViewSettings view_settings;
  Domain::SelectionSettings sel_settings;
  sel_settings.use_pixel_perfect = true;

  std::optional<PropertyTarget> opened_props;
  std::optional<Position> jumped_to;
  std::optional<PropertyTarget> picked_tp;
  std::optional<std::pair<Position, uint64_t>> container_add_req;
  const MapContextActionDispatcher::Context dispatch_ctx{
      .document = &doc, .history = &doc, .session_id = 42,
      .client_data = &fx.cd, .brush_controller = &brush_ctrl,
      .brush_registry = &reg, .mode_coordinator = &mode_coord,
      .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
      .show_notifications = false};

  BrowseTileWindow bt;
  ConfirmationDialog bt_confirm;
  BrowseTileController bt_ctrl;
  bool visible = true;
  const ImVec2 kWide{660.0f, 540.0f};
  auto step = [&]() {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(kWide, ImGuiCond_Always);
      bt_ctrl.processFrame({
          .window = &bt, .confirm_dialog = &bt_confirm, .document = &doc,
          .history = &doc, .client_data = &fx.cd, .brushes = &reg,
          .mutable_brushes = &reg, .brush_controller = &brush_ctrl,
          .app_settings = &app_settings, .view_settings = &view_settings,
          .selection_settings = &sel_settings, .active_session_id = 42,
          .p_visible = &visible,
          .on_open_properties =
              [&](const PropertyTarget &t) { opened_props = t; },
          .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
          .on_pick_teleport_on_map =
              [&](const PropertyTarget &t) { picked_tp = t; },
          .on_open_container_add =
              [&](const Position &p, uint64_t cid) {
                container_add_req = std::pair{p, cid};
              },
          .on_context_action =
              [&](const MapContextAction &act) {
                return MapContextActionDispatcher::dispatch(act, dispatch_ctx);
              },
          .show_notifications = false,
      });
    });
  };

  // 1. Same-tile focus sync, local click, PPM Move Up, PPM Ground Brush, inline Waypoint Copy Name
  doc.getSelectionService().addEntity(SelectionEntry::forItem(bp_pos, 0u, 1988u));
  step();
  require(bt.getSelectedTarget().instance_id == bp_id, "focus backpack");
  doc.getSelectionService().clear();
  doc.getSelectionService().addEntity(SelectionEntry::forGround(bp_pos, 100u));
  step();
  require(bt.getSelectedTarget().instance_id == bp_gnd_id,
          "same-tile pixel-perfect click switches focus to ground");
  doc.getSelectionService().clear();
  doc.getSelectionService().addEntity(SelectionEntry::forItem(bp_pos, 0u, 1988u));
  step();
  require(bt.getSelectedTarget().instance_id == bp_id,
          "same-tile click switches focus back to backpack");

  ImGuiWindow *stack_list = findWindowByLeaf("##BrowseTileStackList");
  require(stack_list != nullptr, "##BrowseTileStackList exists");
  const float row_stride =
      TileStackVisuals::kRowHeight + ImGui::GetStyle().ItemSpacing.y;
  const float stack_x = stack_list->InnerRect.Min.x + 60.0f;
  const float sword_row_y =
      stack_list->DC.CursorStartPos.y + row_stride * 2.0f + 19.0f;
  clickScreenPos(step, stack_x, sword_row_y);
  step();
  require(bt.getSelectedTarget().instance_id == bp_sword_id &&
              doc.getSelectionService().isItemSelected(bp_pos, 0u) &&
              !doc.getSelectionService().isItemSelected(bp_pos, 1u),
          "in-panel click focuses sword locally without mutating SelectionService");

  const float mh = ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
  ImGuiWindow *sw_pop = openContextPopupAt(step, stack_x, sword_row_y);
  require(sw_pop != nullptr, "PPM on stacked sword opens menu");
  clickPopupAtY(step, sw_pop, sw_pop->DC.CursorMaxPos.y - mh * 2.5f); // Move Up
  step();
  require(bp_tile->getItem(0)->getInstanceId() == bp_sword_id &&
              bt.getSelectedTarget().instance_id == bp_sword_id &&
              !doc.undo().empty() &&
              bp_tile->getItem(0)->getInstanceId() == bp_id,
          "PPM Move Up preserves focus and undoes cleanly");

  step();
  stack_list = findWindowByLeaf("##BrowseTileStackList");
  ImGuiWindow *gnd_pop =
      openContextPopupAt(step, stack_x, stack_list->DC.CursorStartPos.y + 19.0f);
  require(gnd_pop != nullptr, "PPM on ground opens menu");
  clickPopupAtY(step, gnd_pop,
                gnd_pop->DC.CursorStartPos.y + mh * 2.5f + 8.0f);
  require(brush_ctrl.getCurrentBrush() == gb_ptr,
          "PPM Select Ground Brush dispatches to MapContextActionDispatcher");

  const float sp_y = ImGui::GetStyle().ItemSpacing.y;
  const float wp_y = stack_list->DC.CursorStartPos.y + row_stride * 3.0f +
                     sp_y * 3.0f + TileEntitiesSection::kMarkerRowH * 0.5f;
  ImGuiWindow *wp_pop = openContextPopupAt(step, stack_x, wp_y);
  require(wp_pop != nullptr, "inline Waypoint PPM opens menu");
  clickPopupAtY(step, wp_pop, wp_pop->DC.CursorStartPos.y + mh * 0.5f);
  require(std::string_view(ImGui::GetClipboardText()) == "Showcase Center",
          "Copy Name on inline Waypoint row copies waypoint name");

  // 2. Container child thumbnail escalation -> root ContainerEditSession + nested Bag
  doc.getSelectionService().clear();
  doc.getSelectionService().addEntity(SelectionEntry::forItem(bp_pos, 0u, 1988u));
  step();
  ImGuiWindow *props_sc = findWindowByLeaf("##BrowseTilePropsScroll");
  require(props_sc != nullptr, "##BrowseTilePropsScroll exists");
  const float fh = ImGui::GetFrameHeightWithSpacing();
  const float thumb0_x = props_sc->DC.CursorStartPos.x + 82.0f + 14.0f;
  const float thumb0_y = props_sc->DC.CursorStartPos.y + fh * 2.0f + 18.0f;

  opened_props.reset();
  clickScreenPos(step, thumb0_x, thumb0_y);
  require(opened_props.has_value() && opened_props->instance_id == bp_child0_id &&
              opened_props->isNestedContainerItem(),
          "clicking compact container child thumbnail escalates nested PropertyTarget");
  {
    EntityPropertiesWindow ep_win;
    ConfirmationDialog ep_confirm;
    EntityPropertiesController ep_ctrl;
    require(ep_ctrl.openForTarget(
                *opened_props,
                {.window = &ep_win, .confirm_dialog = &ep_confirm, .map = &map,
                 .client_data = &fx.cd, .brushes = &reg, .session_id = 42,
                 .map_mutation_epoch = doc.getMapMutationEpoch(),
                 .show_notifications = false}) &&
                ep_ctrl.getContainerSession().getRootInstanceId() == bp_id &&
                ep_ctrl.getContainerSession().getActiveItem()->getInstanceId() ==
                    bp_child0_id &&
                ep_ctrl.getActiveItemSubtitle() == "Inside: Backpack (Slot 1)",
            "child click opens root ContainerEditSession focused on child");
    ep_ctrl.getItemEditMutable().action_id = 2222;
    ep_ctrl.handleWindowAction(
        {.commit_requested = true},
        {.window = &ep_win, .confirm_dialog = &ep_confirm, .document = &doc,
         .history = &doc, .client_data = &fx.cd, .brushes = &reg,
         .active_session_id = 42, .show_notifications = false});
    require(!ep_ctrl.isOpen() &&
                bp_tile->getItem(0)->getContainerItems()[0]->getActionId() ==
                    2222u &&
                !doc.undo().empty() &&
                bp_tile->getItem(0)->getContainerItems()[0]->getActionId() == 0u,
            "committing focused child edit applies atomically and undoes cleanly");

    step();
    opened_props.reset();
    clickScreenPos(step, thumb0_x + 32.0f, thumb0_y);
    require(opened_props.has_value() && opened_props->instance_id == bp_bag_id &&
                ep_ctrl.openForTarget(
                    *opened_props,
                    {.window = &ep_win, .confirm_dialog = &ep_confirm,
                     .map = &map, .client_data = &fx.cd, .brushes = &reg,
                     .session_id = 42,
                     .map_mutation_epoch = doc.getMapMutationEpoch(),
                     .show_notifications = false}) &&
                ep_ctrl.getContainerSession().getActiveItemPath() ==
                    ContainerPath{1u} &&
                ep_ctrl.getActiveItemSubtitle() == "Inside: Backpack (Slot 2)",
            "clicking nested Bag thumbnail roots at Backpack and focuses Bag");
    ep_ctrl.cancel(&ep_win, &ep_confirm);
  }

  // 3. Container [+] quick-add (empty bag enabled -> FindItemDialog -> insert + undo; full bag disabled)
  doc.getSelectionService().clear();
  doc.getSelectionService().addEntity(SelectionEntry::forItem(bag_pos, 0u, 1987u));
  step();
  props_sc = findWindowByLeaf("##BrowseTilePropsScroll");
  container_add_req.reset();
  clickScreenPos(step, props_sc->DC.CursorStartPos.x + 82.0f + 14.0f,
                 props_sc->DC.CursorStartPos.y + fh * 2.0f + 18.0f);
  require(container_add_req.has_value() &&
              container_add_req->first == bag_pos &&
              container_add_req->second == empty_bag_id,
          "clicking [+] on empty Container emits on_open_container_add");
  {
    UI::Dialogs::FindItemDialog find_dlg;
    Services::Search::ItemCatalogService catalog;
    EntityPropertiesController ep_ctrl;
    ep_ctrl.requestDirectContainerItemPick(
        {.session_id = 42, .pos = bag_pos, .container_instance_id = empty_bag_id},
        &find_dlg, &app_settings);
    runImGuiFrame([&]() {
      (void)find_dlg.render({.client_data = &fx.cd, .brush_registry = &reg,
                             .catalog_service = &catalog});
    });
    require(find_dlg.isOpen() && !find_dlg.filteredIndices().empty() &&
                std::ranges::all_of(find_dlg.filteredIndices(), [&](size_t i) {
                  const auto &e = catalog.entries()[i];
                  const ItemType *it = fx.cd.getItemTypeByServerId(e.server_id);
                  return !e.is_creature && it && it->isPickupable();
                }),
            "direct container quick-add sets only_pickupables=true");
    find_dlg.close();
    require(ep_ctrl.handleFindItemResult(
                UI::Dialogs::ConfirmItemAction{.is_creature = false,
                                               .server_id = 2376,
                                               .display_name = "Sword"},
                {.find_item_dialog = &find_dlg, .document = &doc,
                 .history = &doc, .client_data = &fx.cd, .brushes = &reg,
                 .active_session_id = 42, .show_notifications = false}) &&
                bag_tile->getItem(0)->getContainerItems().size() == 1u &&
                !doc.undo().empty() &&
                bag_tile->getItem(0)->getContainerItems().empty(),
            "direct container quick-add inserts item with 1 atomic Undo step");
  }

  doc.getSelectionService().clear();
  doc.getSelectionService().addEntity(SelectionEntry::forItem(full_bag_pos, 0u, 1987u));
  step();
  props_sc = findWindowByLeaf("##BrowseTilePropsScroll");
  container_add_req.reset();
  for (int s = 0; s < 7; ++s) {
    clickScreenPos(step,
                   props_sc->DC.CursorStartPos.x + 82.0f +
                       static_cast<float>(s) * 32.0f + 14.0f,
                   props_sc->DC.CursorStartPos.y + fh * 2.0f + 18.0f);
  }
  require(!container_add_req.has_value(),
          "Container [+] tile must be disabled when container is full");

  // 4. Inline Teleport [Pick] & [Go To] (valid vs unset disabled)
  doc.getSelectionService().clear();
  doc.getSelectionService().addEntity(SelectionEntry::forItem(tp_pos, 0u, 1387u));
  step();
  props_sc = findWindowByLeaf("##BrowseTilePropsScroll");
  const float sep_h = 1.0f + sp_y;
  const float col_x = props_sc->DC.CursorStartPos.x + 82.0f;
  const float col_w = std::max(108.0f, props_sc->WorkRect.Max.x - col_x);
  const float btns_y = props_sc->DC.CursorStartPos.y + fh * 3.0f + sep_h +
                       ImGui::GetFrameHeight() * 0.5f;
  picked_tp.reset();
  clickScreenPos(step, col_x + col_w * 0.25f, btns_y);
  require(picked_tp.has_value() && picked_tp->instance_id == tp_id,
          "inline Teleport [Pick] fires on_pick_teleport_on_map");
  jumped_to.reset();
  clickScreenPos(step, col_x + col_w * 0.75f, btns_y);
  require(jumped_to == tp_dest, "inline Teleport [Go To] fires on_jump_to_pos");

  doc.getSelectionService().clear();
  doc.getSelectionService().addEntity(SelectionEntry::forItem(tp_unset_pos, 0u, 1387u));
  step();
  jumped_to.reset();
  clickScreenPos(step, col_x + col_w * 0.75f, btns_y);
  require(!jumped_to.has_value(),
          "inline Teleport [Go To] disabled when destination is unset");

  // 5. Inline Creature/Spawn selection + Creature Direction click + Rotate-to focus pin
  doc.getSelectionService().clear();
  doc.getSelectionService().addEntity(SelectionEntry::forGround(cr_pos, 100u));
  step();
  stack_list = findWindowByLeaf("##BrowseTileStackList");
  const float cr_y = stack_list->DC.CursorStartPos.y + row_stride + sp_y * 3.0f +
                     TileEntitiesSection::kEntityRowH * 0.5f;
  clickScreenPos(step, stack_x, cr_y);
  require(bt.getSelectedTarget().kind == PropertyTargetKind::Creature &&
              bt.getSelectedTarget().instance_id == cr_id,
          "single-clicking Creature row focuses Creature");
  props_sc = findWindowByLeaf("##BrowseTilePropsScroll");
  const float cmp_lbl_w = std::max(
      82.0f, std::ceil(std::max(ImGui::CalcTextSize("Respawn (s)").x,
                                ImGui::CalcTextSize("Direction").x) +
                       ImGui::GetStyle().ItemSpacing.x));
  clickScreenPos(step, props_sc->DC.CursorStartPos.x + cmp_lbl_w + 16.0f,
                 props_sc->DC.CursorStartPos.y + fh + sep_h + 16.0f);
  require(cr_tile->getCreature()->direction == 0 && !doc.undo().empty() &&
              cr_tile->getCreature()->direction == 2,
          "inline Creature Direction tile commits and undoes cleanly");
  clickScreenPos(step, stack_x, cr_y + TileEntitiesSection::kEntityRowH + sp_y);
  require(bt.getSelectedTarget().kind == PropertyTargetKind::Spawn &&
              bt.getSelectedTarget().instance_id == sp_id,
          "single-clicking Spawn row focuses Spawn");

  doc.getSelectionService().clear();
  doc.getSelectionService().selectTile(&map, rot_pos);
  step();
  require(bt.getSelectedTarget().instance_id == rot_sword_id,
          "whole-tile selection starts on topmost sword");
  stack_list = findWindowByLeaf("##BrowseTileStackList");
  clickScreenPos(step, stack_list->InnerRect.Min.x + 60.0f,
                 stack_list->DC.CursorStartPos.y + row_stride + 19.0f);
  step();
  require(bt.getSelectedTarget().instance_id == chair_id, "local focus chair");
  props_sc = findWindowByLeaf("##BrowseTilePropsScroll");
  clickScreenPos(step, props_sc->DC.CursorStartPos.x + 82.0f + 52.0f,
                 props_sc->DC.CursorStartPos.y + fh * 2.0f + 20.0f);
  step();
  require(rot_tile->getItem(0)->getServerId() == 1651u &&
              bt.getSelectedTarget().instance_id == chair_id &&
              !doc.undo().empty() && rot_tile->getItem(0)->getServerId() == 1650u,
          "inline Rotate-to commit keeps focus pinned on chair and undoes cleanly");
}

void testInlineSpawnRosterInBrowseTile() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  BrushRegistry reg;
  reg.setClientDataService(&fx.cd);
  IBrush *dragon_brush = reg.upsertCreatureBrush("Dragon", Outfit{}, false);
  require(dragon_brush != nullptr, "Dragon brush registered");

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  MockDocumentSession doc(map, &fx.cd);
  BrushController brush_ctrl;
  brush_ctrl.setBrushRegistry(&reg);
  brush_ctrl.initialize(&map, &doc.getHistoryManager(), &fx.cd);
  AppLogic::CanvasModeCoordinator mode_coord(brush_ctrl, {});

  const Position sp_pos{20, 20, 7}, c1_pos{21, 20, 7}, c2_pos{20, 21, 7};
  map.getOrCreateTile(sp_pos)->setGround(fx.makeItem(100));
  map.getTile(sp_pos)->setSpawn(std::make_unique<Spawn>(sp_pos, 3));
  Tile *c1_tile = map.getOrCreateTile(c1_pos);
  c1_tile->setGround(fx.makeItem(100));
  c1_tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  Tile *c2_tile = map.getOrCreateTile(c2_pos);
  c2_tile->setGround(fx.makeItem(100));
  c2_tile->setCreature(std::make_unique<Creature>("Sam", 75, 1, true));
  const uint64_t sp_id = map.getTile(sp_pos)->getSpawn()->getInstanceId();
  const uint64_t c1_id = c1_tile->getCreature()->getInstanceId();

  std::optional<PropertyTarget> opened_props;
  std::optional<Position> jumped_to;
  const MapContextActionDispatcher::Context dispatch_ctx{
      .document = &doc, .history = &doc, .session_id = 55,
      .client_data = &fx.cd, .brush_controller = &brush_ctrl,
      .brush_registry = &reg, .mode_coordinator = &mode_coord,
      .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
      .show_notifications = false};

  Services::AppSettings app_settings;
  Services::ViewSettings view_settings;
  BrowseTileWindow bt;
  ConfirmationDialog bt_confirm;
  BrowseTileController bt_ctrl;
  bool visible = true;
  const ImVec2 kWide{660.0f, 540.0f};
  auto step = [&]() {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(kWide, ImGuiCond_Always);
      bt_ctrl.processFrame({
          .window = &bt, .confirm_dialog = &bt_confirm, .document = &doc,
          .history = &doc, .client_data = &fx.cd, .brushes = &reg,
          .mutable_brushes = &reg, .brush_controller = &brush_ctrl,
          .app_settings = &app_settings, .view_settings = &view_settings,
          .active_session_id = 55, .p_visible = &visible,
          .on_open_properties =
              [&](const PropertyTarget &t) { opened_props = t; },
          .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
          .on_context_action =
              [&](const MapContextAction &act) {
                return MapContextActionDispatcher::dispatch(act, dispatch_ctx);
              },
          .show_notifications = false,
      });
    });
  };

  doc.getSelectionService().addEntity(SelectionEntry::forSpawn(sp_pos));
  step();
  step();
  ImGuiWindow *sp_scroll = findWindowByLeaf("##SpawnCreaturesScroll");
  require(sp_scroll != nullptr, "##SpawnCreaturesScroll exists");
  const float row0_x = sp_scroll->InnerRect.Min.x + 40.0f;
  const float row0_y = sp_scroll->DC.CursorStartPos.y + 18.0f;

  jumped_to.reset();
  clickScreenPos(step, row0_x, row0_y);
  require(jumped_to == c1_pos, "clicking inline Spawn creature row jumps");

  const float frame_h = ImGui::GetFrameHeight();
  const float sp_x = ImGui::GetStyle().ItemSpacing.x;
  const float suffix_w = ImGui::CalcTextSize("s").x + 4.0f;
  const float plus_btn_x =
      sp_scroll->InnerRect.Max.x - frame_h - sp_x - suffix_w - frame_h * 0.5f;
  clickScreenPos(step, plus_btn_x, row0_y);
  require(c1_tile->getCreature()->spawn_time == 65 && doc.canUndo() &&
              !doc.undo().empty() && c1_tile->getCreature()->spawn_time == 60,
          "per-creature inline step commits in 1 undo step");

  step();
  sp_scroll = findWindowByLeaf("##SpawnCreaturesScroll");
  ImGuiWindow *props_sc = findWindowByLeaf("##BrowseTilePropsScroll");
  bt.setBatchSpawnTime(185);
  clickScreenPos(step, props_sc->InnerRect.Max.x - 45.0f,
                 sp_scroll->Pos.y - frame_h * 0.5f - 8.0f);
  require(c1_tile->getCreature()->spawn_time == 185 &&
              c2_tile->getCreature()->spawn_time == 185 &&
              !doc.undo().empty() &&
              c1_tile->getCreature()->spawn_time == 60 &&
              c2_tile->getCreature()->spawn_time == 75,
          "inline batch spawn time commits all creatures in 1 undo step");

  step();
  sp_scroll = findWindowByLeaf("##SpawnCreaturesScroll");
  const float mh = ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
  const float r0y = sp_scroll->DC.CursorStartPos.y + 18.0f;
  opened_props.reset();
  ImGuiWindow *rmb = openContextPopupAt(step, row0_x, r0y);
  clickPopupAtY(step, rmb, rmb->DC.CursorStartPos.y + mh * 0.5f);
  require(opened_props.has_value() && opened_props->instance_id == c1_id,
          "inline RMB Properties... emits creature target");

  rmb = openContextPopupAt(step, row0_x, r0y);
  clickPopupAtY(step, rmb, rmb->DC.CursorStartPos.y + mh * 2.5f);
  require(brush_ctrl.getCurrentBrush() == dragon_brush,
          "inline RMB Select Creature Brush activates Dragon brush");

  rmb = openContextPopupAt(step, row0_x, r0y);
  clickPopupAtY(step, rmb, rmb->DC.CursorMaxPos.y - mh * 0.5f);
  require(!c1_tile->hasCreature() &&
              bt.getSelectedTarget().kind == PropertyTargetKind::Spawn &&
              !doc.undo().empty() && c1_tile->hasCreature(),
          "inline RMB Delete Creature commits keeping Spawn focused");

  step();
  sp_scroll = findWindowByLeaf("##SpawnCreaturesScroll");
  clickScreenPos(step, sp_scroll->InnerRect.Max.x - 12.0f,
                 sp_scroll->DC.CursorStartPos.y + 18.0f);
  require(!c1_tile->hasCreature() &&
              bt.getSelectedTarget().instance_id == sp_id &&
              !doc.undo().empty() && c1_tile->hasCreature(),
          "inline Trash button deletes creature keeping Spawn focused");
}

void testFormatCapabilitiesAndFluidPropagation() {
  PropertiesTestFixture fx;
  {
    ItemType podium;
    podium.server_id = 35100;
    podium.client_id = 35100;
    podium.name = "podium of vigour";
    podium.item_type = ItemTypeEnum::Podium;
    fx.addItemTypeIfMissing(std::move(podium));

    ItemType vial;
    vial.server_id = 2006;
    vial.client_id = 2006;
    vial.name = "vial";
    vial.group = ItemGroup::Fluid;
    fx.addItemTypeIfMissing(std::move(vial));

    ItemType classified;
    classified.server_id = 39150;
    classified.client_id = 39150;
    classified.name = "classified blade";
    classified.flags = ItemFlag::Pickupable;
    classified.classification = 4;
    fx.addItemTypeIfMissing(std::move(classified));
    fx.cd.rebuildItemIndexes();
  }

  // 1) TFS 10.98 (items 3.60) enables native Podium (Attr 40) & Forge Tier (Attr 41)
  ChunkedMap tfs_map;
  tfs_map.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  tfs_map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Tfs,
      .otbm_version = OtbmVersion::V4,
      .fluid_mapping = FluidMapping::Tfs,
  });

  const Position pos{15, 15, 7};
  Tile *tfs_tile = tfs_map.getOrCreateTile(pos);
  tfs_tile->setGround(fx.makeItem(100));

  auto pod = fx.makeItem(35100);
  pod->setPodiumData(PodiumData{.direction = 2u, .look_type = 128u});
  Item *pod_ptr = pod.get();
  tfs_tile->addItem(std::move(pod));
  const uint64_t pod_id = pod_ptr->getInstanceId();

  auto blade = fx.makeItem(39150);
  Item *blade_ptr = blade.get();
  tfs_tile->addItem(std::move(blade));
  const uint64_t blade_id = blade_ptr->getInstanceId();

  auto bp = fx.makeItem(1988);
  Item *bp_ptr = bp.get();
  tfs_tile->addItem(std::move(bp));
  auto nested_pod = fx.makeItem(35100);
  nested_pod->setPodiumData(PodiumData{.direction = 2u, .look_type = 128u});
  Item *nested_pod_ptr = nested_pod.get();
  tfs_tile->addContainerItem(*bp_ptr, std::move(nested_pod));
  const uint64_t nested_pod_id = nested_pod_ptr->getInstanceId();

  EntityPropertyEditModel model;
  require(model.loadTarget({PropertyTargetKind::Item, pos, pod_id}, tfs_map,
                           &fx.cd, &fx.brushes) &&
              model.getActiveItemCapabilities().is_podium &&
              model.getItemEdit().podium.has_value() &&
              model.getItemEdit().podium->look_type == 128u,
          "EntityPropertyEditModel must enable Podium on TFS 10.98 (items 3.60)");

  require(model.loadTarget({PropertyTargetKind::Item, pos, blade_id}, tfs_map,
                           &fx.cd, &fx.brushes) &&
              model.getActiveItemCapabilities().supports_tier,
          "EntityPropertyEditModel must enable Tier on TFS 10.98 (items 3.60)");

  PropertyTarget nested_target{PropertyTargetKind::Item, pos, nested_pod_id};
  nested_target.container_path.push_back(bp_ptr->getInstanceId());
  require(model.loadTarget(nested_target, tfs_map, &fx.cd, &fx.brushes) &&
              model.getActiveItemCapabilities().is_podium,
          "ContainerSessionActions must enable Podium for nested items on TFS 10.98");

  UI::BrowseTile::TileEntityInspector tfs_inspector;
  tfs_inspector.sync({PropertyTargetKind::Item, pos, pod_id},
                     {.map = &tfs_map, .tile = tfs_tile, .client_data = &fx.cd,
                      .brushes = &fx.brushes, .map_mutation_epoch = 1u},
                     true);
  require(tfs_inspector.getItemCapabilities().is_podium,
          "TileEntityInspector must enable Podium on TFS 10.98");

  // 2) Canary V5 omits Podium/Tier under strict 9-attr and propagates FluidMapping
  ChunkedMap canary_map;
  canary_map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  canary_map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V5,
      .compress_gzip = false,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .spawn_codec_id = std::string(SpawnCodecs::kCanarySplit),
      .zone_system_id = std::string(ZoneSystems::kCanary),
      .fluid_mapping = FluidMapping::Srv,
  });

  Tile *canary_tile = canary_map.getOrCreateTile(pos);
  canary_tile->setGround(fx.makeItem(100));
  auto c_pod = fx.makeItem(35100);
  Item *c_pod_ptr = c_pod.get();
  canary_tile->addItem(std::move(c_pod));
  const uint64_t c_pod_id = c_pod_ptr->getInstanceId();
  auto vial = fx.makeItem(2006, 5);
  Item *vial_ptr = vial.get();
  canary_tile->addItem(std::move(vial));
  const uint64_t vial_id = vial_ptr->getInstanceId();
  auto c_blade = fx.makeItem(39150);
  Item *c_blade_ptr = c_blade.get();
  canary_tile->addItem(std::move(c_blade));
  const uint64_t c_blade_id = c_blade_ptr->getInstanceId();

  require(model.loadTarget({PropertyTargetKind::Item, pos, c_pod_id}, canary_map,
                           &fx.cd, &fx.brushes) &&
              !model.getActiveItemCapabilities().is_podium &&
              model.getActiveItemCapabilities().podium_omitted_by_format,
          "EntityPropertyEditModel must omit Podium on Canary OTBM v5");

  require(model.loadTarget({PropertyTargetKind::Item, pos, c_blade_id}, canary_map,
                           &fx.cd, &fx.brushes) &&
              !model.getActiveItemCapabilities().supports_tier &&
              model.getActiveItemCapabilities().tier_omitted_by_format,
          "EntityPropertyEditModel must omit Tier on Canary OTBM v5");

  require(model.loadTarget({PropertyTargetKind::Item, pos, vial_id}, canary_map,
                           &fx.cd, &fx.brushes) &&
              model.getActiveItemCapabilities().is_fluid_container &&
              model.getActiveItemCapabilities().fluid_mapping == FluidMapping::Srv,
          "EntityPropertyEditModel must propagate map FormatProfile FluidMapping");

  UI::BrowseTile::TileEntityInspector canary_inspector;
  const UI::BrowseTile::TileEntityInspector::Context ictx{
      .map = &canary_map,
      .tile = canary_tile,
      .client_data = &fx.cd,
      .brushes = &fx.brushes,
      .map_mutation_epoch = 1u,
  };
  canary_inspector.sync({PropertyTargetKind::Item, pos, c_pod_id}, ictx, true);
  require(!canary_inspector.getItemCapabilities().is_podium &&
              canary_inspector.getItemCapabilities().podium_omitted_by_format,
          "TileEntityInspector must omit Podium on Canary OTBM v5");

  canary_inspector.sync({PropertyTargetKind::Item, pos, vial_id}, ictx, true);
  require(canary_inspector.getItemCapabilities().is_fluid_container &&
              canary_inspector.getItemCapabilities().fluid_mapping == FluidMapping::Srv,
          "TileEntityInspector must propagate map FormatProfile FluidMapping");
}

} // namespace

int main() {
  try {
    testSelectionSyncPpmInlineControlsAndContainerQuickAdd();
    testInlineSpawnRosterInBrowseTile();
    testFormatCapabilitiesAndFluidPropagation();
    std::cout << "BrowseTileInspectorUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "BrowseTileInspectorUiTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
