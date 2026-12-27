#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Outfit.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseTileController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Services/AppSettings.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/ViewSettings.h"
#include "Tests/PropertiesRound4UiTests.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Widgets/Properties/TileEntitiesSection.h"
#include "UI/Widgets/Properties/TileStackVisuals.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace PropertiesTilePropsUiTests {

inline void runAll() {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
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
  PropertiesTestFixture fx;
  {
    ItemType pod{};
    pod.server_id = 35973;
    pod.client_id = 35973;
    pod.name = "podium of renown";
    pod.item_type = ItemTypeEnum::Podium;
    fx.cd.getItemTypes().push_back(std::move(pod));

    ItemType book{};
    book.server_id = 1950;
    book.client_id = 1950;
    book.name = "book";
    book.flags =
        ItemFlag::CanReadText | ItemFlag::CanWriteText | ItemFlag::Pickupable;
    book.maxTextLen = 512;
    fx.cd.getItemTypes().push_back(std::move(book));
    fx.cd.rebuildItemIndexes();
  }

  BrushRegistry reg;
  reg.setClientDataService(&fx.cd);
  auto gb = std::make_unique<GroundBrush>("grass_ground", 100u, reg);
  gb->addGroundItem(100u, 10u);
  auto *gb_ptr = gb.get();
  reg.addBrush(std::move(gb));

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = toRawOtbmVersion(OtbmVersion::V4),
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
  MockDocumentSession doc(map, &fx.cd);

  BrushController brush_ctrl;
  brush_ctrl.setBrushRegistry(&reg);
  brush_ctrl.initialize(&map, &doc.getHistoryManager(), &fx.cd);
  AppLogic::CanvasModeCoordinator mode_coord(brush_ctrl, {});

  // Build showcase tiles covering Teleport, Container+Markers, Podium(House), Spawn+Creature, Writable
  const Position tp_pos{10, 10, 7};
  const Position tp_dest{22, 22, 7};
  map.getOrCreateTile(tp_dest)->setGround(fx.makeItem(100));
  Tile *tp_tile = map.getOrCreateTile(tp_pos);
  tp_tile->setGround(fx.makeItem(100));
  auto tp_item = fx.makeItem(1387);
  tp_item->setTeleportDestination(tp_dest);
  tp_tile->addItem(std::move(tp_item));
  const uint64_t tp_id = tp_tile->getItem(0)->getInstanceId();

  const Position bp_pos{12, 10, 7};
  Tile *bp_tile = map.getOrCreateTile(bp_pos);
  bp_tile->setGround(fx.makeItem(100));
  auto bp_item = fx.makeItem(1988);
  Item *bp_ptr = bp_item.get();
  bp_tile->addItem(std::move(bp_item));
  bp_tile->addContainerItem(*bp_ptr, fx.makeItem(2148, 50)); // slot 0: gold coin
  auto nested_bag = fx.makeItem(1987);                       // slot 1: nested bag
  Item *nested_bag_ptr = nested_bag.get();
  bp_tile->addContainerItem(*bp_ptr, std::move(nested_bag));
  bp_tile->addContainerItem(*nested_bag_ptr, fx.makeItem(2376));
  bp_tile->addItem(fx.makeItem(2376));                       // stacked sword above bp
  map.addWaypoint("Showcase Center", bp_pos);
  map.addTown(1u, "Thais", bp_pos);
  const uint64_t bp_gnd_id = bp_tile->getGround()->getInstanceId();
  const uint64_t bp_id = bp_tile->getItem(0)->getInstanceId();
  const uint64_t bp_child0_id = bp_ptr->getContainerItems()[0]->getInstanceId();
  const uint64_t bp_bag_id = bp_ptr->getContainerItems()[1]->getInstanceId();
  const uint64_t bp_sword_id = bp_tile->getItem(1)->getInstanceId();

  const Position pod_pos{14, 10, 7};
  auto house = std::make_unique<House>(1u);
  house->addTile(pod_pos);
  map.addHouse(std::move(house));
  Tile *pod_tile = map.getOrCreateTile(pod_pos);
  pod_tile->setHouseId(1u);
  pod_tile->addFlag(TileFlag::ProtectionZone);
  pod_tile->setGround(fx.makeItem(100));
  auto pod_item = fx.makeItem(35973);
  PodiumData pd{};
  pd.look_type = 134;
  pd.look_mount = 373;
  pd.direction = 2;
  pod_item->setPodiumData(pd);
  pod_tile->addItem(std::move(pod_item));
  const uint64_t pod_id = pod_tile->getItem(0)->getInstanceId();

  const Position sp_pos{16, 10, 7};
  Tile *sp_tile = map.getOrCreateTile(sp_pos);
  sp_tile->setGround(fx.makeItem(100));
  sp_tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  sp_tile->setSpawn(
      std::make_unique<Spawn>(sp_pos, 5, SpawnKind::Monster | SpawnKind::Npc, 2));
  const uint64_t cr_id = sp_tile->getCreature()->getInstanceId();
  const uint64_t sp_id = sp_tile->getSpawn()->getInstanceId();

  const Position bk_pos{18, 10, 7};
  Tile *bk_tile = map.getOrCreateTile(bk_pos);
  bk_tile->setGround(fx.makeItem(100));
  auto bk_item = fx.makeItem(1950);
  bk_item->setText("Hybrid A1+A3 test note.");
  bk_tile->addItem(std::move(bk_item));
  const uint64_t bk_id = bk_tile->getItem(0)->getInstanceId();

  Services::AppSettings app_settings;
  Services::ViewSettings view_settings;
  Domain::SelectionSettings sel_settings;

  std::optional<PropertyTarget> opened_props;
  std::optional<Position> jumped_to;
  std::optional<PropertyTarget> picked_tp;
  std::optional<std::pair<Position, uint64_t>> container_add_req;
  const MapContextActionDispatcher::Context dispatch_ctx{
      .document = &doc,
      .history = &doc,
      .session_id = 42,
      .client_data = &fx.cd,
      .brush_controller = &brush_ctrl,
      .brush_registry = &reg,
      .mode_coordinator = &mode_coord,
      .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
      .show_notifications = false,
  };

  BrowseTileWindow bt;
  ConfirmationDialog bt_confirm;
  BrowseTileController bt_ctrl;

  auto findWin = [](std::string_view needle) -> ImGuiWindow * {
    ImGuiContext *g = ImGui::GetCurrentContext();
    if (!g) return nullptr;
    for (ImGuiWindow *w : g->Windows) {
      if (!w || !w->Name) continue;
      const std::string_view name(w->Name);
      const size_t slash = name.rfind('/');
      const std::string_view leaf =
          (slash != std::string_view::npos) ? name.substr(slash + 1u) : name;
      if (leaf.find(needle) != std::string_view::npos) {
        return w;
      }
    }
    return nullptr;
  };

  bool visible = true;
  auto renderAtSize = [&](ImVec2 sz) {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(sz, ImGuiCond_Always);
      bt_ctrl.processFrame({
          .window = &bt,
          .confirm_dialog = &bt_confirm,
          .document = &doc,
          .history = &doc,
          .client_data = &fx.cd,
          .brushes = &reg,
          .mutable_brushes = &reg,
          .brush_controller = &brush_ctrl,
          .app_settings = &app_settings,
          .view_settings = &view_settings,
          .selection_settings = &sel_settings,
          .active_session_id = 42,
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
  auto clickAt = [&](ImVec2 sz, float x, float y) {
    ImGuiIO &io = ImGui::GetIO();
    io.AddMousePosEvent(x, y);
    renderAtSize(sz);
    io.AddMouseButtonEvent(0, true);
    renderAtSize(sz);
    io.AddMouseButtonEvent(0, false);
    renderAtSize(sz);
  };
  auto openPopupAt = [&](ImVec2 sz, float x, float y) -> ImGuiWindow * {
    ImGuiIO &io = ImGui::GetIO();
    io.AddMousePosEvent(x, y);
    renderAtSize(sz);
    io.AddMouseButtonEvent(1, true);
    renderAtSize(sz);
    io.AddMouseButtonEvent(1, false);
    renderAtSize(sz);
    ImGuiContext *g = ImGui::GetCurrentContext();
    return (g && !g->OpenPopupStack.empty()) ? g->OpenPopupStack.back().Window
                                             : nullptr;
  };

  // 1. Adaptive A1+A3 Layout Breakpoints + Hysteresis + Both Light & Dark Themes
  doc.getSelectionService().clear();
  doc.getSelectionService().selectItem(&map, tp_pos, 0u);

  const ImVec2 kNarrow{330.0f, 620.0f};
  const ImVec2 kWide{620.0f, 520.0f};
  const ImVec2 kBottomDock{680.0f, 300.0f};
  const ImVec2 kWideShort{500.0f, 300.0f};
  const ImVec2 kHyst{530.0f, 520.0f};

  ApplyDocumentLightTheme();
  renderAtSize(kNarrow);
  require(!bt.isWideLayout(), "WaveB A1+A3: 330x620 must use Narrow vertical split");
  renderAtSize(kHyst);
  require(!bt.isWideLayout(), "WaveB A1+A3: 530x520 from Narrow must stay Narrow (hysteresis)");
  renderAtSize(kWide);
  require(bt.isWideLayout(), "WaveB A1+A3: 620x520 must switch to Wide horizontal split");
  renderAtSize(kHyst);
  require(bt.isWideLayout(), "WaveB A1+A3: 530x520 from Wide must stay Wide (hysteresis)");
  renderAtSize(kNarrow);
  require(!bt.isWideLayout(), "WaveB A1+A3: 330x620 must switch back to Narrow");
  renderAtSize(kWideShort);
  require(bt.isWideLayout(), "WaveB A1+A3: 500x300 wide-short dock must switch to Wide");
  renderAtSize(kBottomDock);
  require(bt.isWideLayout(), "WaveB A1+A3: 680x300 bottom dock must use Wide");

  // Teleport: standardized "Properties" CTA in Right Header; Pick/Go To inline below Destination X/Y/Z
  ApplyDocumentDarkTheme();
  renderAtSize(kWide);
  require(bt.getSelectedTarget().instance_id == tp_id &&
              std::string_view(bt.resolveInspectorCtaLabel()) == "Properties",
          "Wave2: Teleport right-header CTA must be standardized to 'Properties'");
  ImGuiWindow *insp_pane = findWin("##BrowseTileInspectorPane");
  ImGuiWindow *props_scroll = findWin("##BrowseTilePropsScroll");
  require(insp_pane != nullptr && props_scroll != nullptr,
          "WaveB: ##BrowseTileInspectorPane & ##BrowseTilePropsScroll exist");
  const float hdr_h_tp = std::max(30.0f, ImGui::GetFrameHeight() + 7.0f);
  require(std::abs((insp_pane->Size.y - hdr_h_tp) - props_scroll->Size.y) <= 1.0f,
          "Round5 #4: Right pane must have zero bottom footer (props scroll fills 100% below header)");
  const float hdr_y = insp_pane->InnerRect.Min.y + hdr_h_tp * 0.5f;
  const float fh = ImGui::GetFrameHeightWithSpacing();
  const float sep_h = 1.0f + ImGui::GetStyle().ItemSpacing.y;
  const float tp_input_x = props_scroll->DC.CursorStartPos.x + 82.0f;
  const float tp_input_w =
      std::max(108.0f, props_scroll->WorkRect.Max.x - tp_input_x);
  const float tp_btns_y =
      props_scroll->DC.CursorStartPos.y + fh * 3.0f + sep_h +
      ImGui::GetFrameHeight() * 0.5f;
  picked_tp.reset();
  clickAt(kWide, tp_input_x + tp_input_w * 0.25f, tp_btns_y);
  require(picked_tp.has_value() && picked_tp->instance_id == tp_id,
          "Round5 #4: clicking inline Teleport Pick button must emit on_pick_teleport_on_map");
  jumped_to.reset();
  clickAt(kWide, tp_input_x + tp_input_w * 0.75f, tp_btns_y);
  require(jumped_to == tp_dest,
          "Round5 #4: clicking inline Teleport Go To button must invoke on_jump_to_pos");
  opened_props.reset();
  clickAt(kWide, insp_pane->InnerRect.Max.x - 36.0f, hdr_y);
  require(opened_props.has_value() && opened_props->instance_id == tp_id,
          "Round4 #9: clicking right-header Properties CTA must emit on_open_properties");

  // 2. Backpack (Container): standardized "Properties" CTA, clicking compact child thumbnail escalates to child,
  //    and clicking the 28x28 [+] quick-add slot emits on_open_container_add!
  doc.getSelectionService().clear();
  doc.getSelectionService().selectItem(&map, bp_pos, 0u);
  ApplyDocumentLightTheme();
  renderAtSize(kWide);
  require(bt.getSelectedTarget().instance_id == bp_id &&
              std::string_view(bt.resolveInspectorCtaLabel()) == "Properties",
          "Wave2: Backpack right-header CTA must be standardized to 'Properties'");
  props_scroll = findWin("##BrowseTilePropsScroll");
  require(props_scroll != nullptr, "WaveB: ##BrowseTilePropsScroll exists");
  opened_props.reset();
  // Action ID row + Unique ID row + Separator -> Contents row thumbnail 0
  const float thumb0_x = props_scroll->DC.CursorStartPos.x + 82.0f + 14.0f;
  const float thumb0_y = props_scroll->DC.CursorStartPos.y + fh * 2.0f + 18.0f;
  clickAt(kWide, thumb0_x, thumb0_y);
  require(opened_props.has_value() &&
              opened_props->kind == PropertyTargetKind::Item &&
              opened_props->instance_id == bp_child0_id &&
              opened_props->isNestedContainerItem(),
          "WaveB A1+A3: clicking compact Container child thumbnail must escalate to floating Properties for that child");

  // Click 28x28 [+] slot immediately after the 2 child thumbnails (index 2)
  container_add_req.reset();
  clickAt(kWide, thumb0_x + 32.0f * 2.0f, thumb0_y);
  require(container_add_req.has_value() &&
              container_add_req->first == bp_pos &&
              container_add_req->second == bp_id,
          "Round5 #2: clicking Container [+] tile in Tile Properties must emit on_open_container_add");

  // Regression #1: Opening the emitted nested child target in EntityPropertiesController
  // must open ContainerEditSession on the root Backpack and focus the clicked child!
  {
    EntityPropertiesWindow ep_win;
    ConfirmationDialog ep_confirm;
    EntityPropertiesController ep_ctrl;
    auto epProc = [&]() {
      return EntityPropertiesController::ProcessContext{
          .window = &ep_win,
          .confirm_dialog = &ep_confirm,
          .document = &doc,
          .history = &doc,
          .client_data = &fx.cd,
          .brushes = &reg,
          .active_session_id = 42,
          .show_notifications = false,
      };
    };
    require(ep_ctrl.openForTarget(
                *opened_props,
                {.window = &ep_win,
                 .confirm_dialog = &ep_confirm,
                 .map = &map,
                 .client_data = &fx.cd,
                 .brushes = &reg,
                 .session_id = 42,
                 .map_mutation_epoch = doc.getMapMutationEpoch(),
                 .show_notifications = false}),
            "WaveB Fix1: openForTarget on non-container child thumbnail must succeed");
    require(ep_ctrl.getContainerSession().isOpen() &&
                ep_ctrl.getTarget().instance_id == bp_id &&
                ep_ctrl.getContainerSession().getRootInstanceId() == bp_id &&
                ep_ctrl.getContainerSession().getActiveItem() != nullptr &&
                ep_ctrl.getContainerSession().getActiveItem()->getInstanceId() ==
                    bp_child0_id &&
                ep_ctrl.getActiveItemSubtitle() == "Inside: Backpack (Slot 1)",
            "WaveB Fix1: non-container child click must open root ContainerEditSession and focus clicked child");
    ep_ctrl.getItemEditMutable().action_id = 2222;
    ep_ctrl.getItemEditMutable().count = 33;
    ep_ctrl.handleWindowAction({.commit_requested = true}, epProc());
    require(!ep_ctrl.isOpen() &&
                bp_tile->getItem(0)->getInstanceId() == bp_id &&
                bp_tile->getItem(0)->getContainerItems()[0]->getActionId() == 2222u &&
                bp_tile->getItem(0)->getContainerItems()[0]->getCount() == 33u,
            "WaveB Fix1: committing focused child edit must preserve root container and apply atomically");
    require(!doc.undo().empty() &&
                bp_tile->getItem(0)->getContainerItems()[0]->getActionId() == 0u &&
                bp_tile->getItem(0)->getContainerItems()[0]->getCount() == 50u,
            "WaveB Fix1: Undo must revert focused container child edit");

    // Click thumbnail 1 (nested Bag) -> must root at outer Backpack, open Bag panel, focus Bag
    renderAtSize(kWide);
    opened_props.reset();
    clickAt(kWide, thumb0_x + 32.0f, thumb0_y);
    require(opened_props.has_value() && opened_props->instance_id == bp_bag_id &&
                opened_props->isNestedContainerItem(),
            "WaveB Fix1: clicking nested Bag thumbnail must emit nested PropertyTarget");
    require(ep_ctrl.openForTarget(
                *opened_props,
                {.window = &ep_win,
                 .confirm_dialog = &ep_confirm,
                 .map = &map,
                 .client_data = &fx.cd,
                 .brushes = &reg,
                 .session_id = 42,
                 .map_mutation_epoch = doc.getMapMutationEpoch(),
                 .show_notifications = false}),
            "WaveB Fix1: openForTarget on nested container child must succeed");
    const auto &open_conts = ep_ctrl.getContainerSession().getOpenContainers();
    const bool bag_panel_open =
        std::find(open_conts.begin(), open_conts.end(), ContainerPath{1u}) !=
        open_conts.end();
    require(ep_ctrl.getContainerSession().isOpen() &&
                ep_ctrl.getContainerSession().getRootInstanceId() == bp_id &&
                bag_panel_open &&
                ep_ctrl.getContainerSession().getActiveItemPath() ==
                    ContainerPath{1u} &&
                ep_ctrl.getActiveItemSubtitle() == "Inside: Backpack (Slot 2)",
            "WaveB Fix1: nested container child click must root at outer Backpack, open Bag panel, and focus Bag");
    ep_ctrl.cancel(&ep_win, &ep_confirm);
  }

  // Render across all 3 geometries + Dark theme for Podium, Spawn, Creature, Writable
  auto verifyEntityCta = [&](const Position &p, uint64_t expected_id,
                             std::string_view expected_cta, auto select_fn) {
    doc.getSelectionService().clear();
    select_fn();
    for (const ImVec2 &sz : {kNarrow, kWide, kBottomDock}) {
      ApplyDocumentLightTheme();
      renderAtSize(sz);
      ApplyDocumentDarkTheme();
      renderAtSize(sz);
    }
    require(bt.getSelectedTarget().instance_id == expected_id &&
                std::string_view(bt.resolveInspectorCtaLabel()) == expected_cta,
            std::string("WaveB A1+A3: CTA mismatch for ") +
                std::string(expected_cta));
  };

  verifyEntityCta(pod_pos, pod_id, "Properties",
                  [&]() { doc.getSelectionService().selectItem(&map, pod_pos, 0u); });

  // Round4 #1/#2 + Round5 #3: Top context bar & bottom footers removed; Items header hosts 4 Zone flags + sep + Delete
  {
    renderAtSize(kWide);
    ImGuiWindow *bt_win = findWin("Tile Properties###BrowseTile");
    ImGuiWindow *st_pane = findWin("##BrowseTileStackPane");
    ImGuiWindow *in_pane = findWin("##BrowseTileInspectorPane");
    ImGuiWindow *st_list = findWin("##BrowseTileStackList");
    require(bt_win != nullptr && st_pane != nullptr && in_pane != nullptr &&
                st_list != nullptr,
            "Round4 #1: Tile Properties window & panes exist");
    require(std::abs(st_pane->Pos.y - bt_win->InnerRect.Min.y) <= 1.0f &&
                std::abs(in_pane->Pos.y - st_pane->Pos.y) <= 1.0f,
            "Round4 #1: top 30px context bar must be deleted so left & right panes align at window top");

    const float hdr_h = std::max(30.0f, ImGui::GetFrameHeight() + 7.0f);
    require(std::abs((st_pane->Size.y - hdr_h) - st_list->Size.y) <= 1.0f,
            "Round5 #3: Left pane must have zero bottom footer (TileStackView fills 100% below header)");

    const float btn_sz = std::max(22.0f, hdr_h - 8.0f);
    constexpr float flag_gap = 3.0f;
    constexpr float sep_total = 9.0f; // 4px pad + 1px line + 4px pad
    const float right_total =
        btn_sz * 4.0f + flag_gap * 3.0f + sep_total + btn_sz;
    const float flags_x0 = st_pane->InnerRect.Max.x - 8.0f - right_total;
    const float flag_y = st_pane->InnerRect.Min.y + hdr_h * 0.5f;

    clickAt(kWide, flags_x0 + btn_sz * 0.5f, flag_y); // PZ (locked by House #1)
    require(pod_tile->hasFlag(TileFlag::ProtectionZone),
            "Round4 #2: PZ flag on house tile must stay locked enabled in Items header");
    clickAt(kWide, flags_x0 + (btn_sz + flag_gap) + btn_sz * 0.5f, flag_y); // NoPvP
    require(pod_tile->hasFlag(TileFlag::NoPvp) && doc.canUndo(),
            "Round4 #2: clicking NoPvP flag toggle in Items header must apply with undo history");
    require(!doc.undo().empty() && !pod_tile->hasFlag(TileFlag::NoPvp),
            "Round4 #2: Undo must revert tile flag toggle");
  }

  verifyEntityCta(sp_pos, sp_id, "Properties",
                  [&]() { doc.getSelectionService().selectSpawn(&map, sp_pos); });
  verifyEntityCta(sp_pos, cr_id, "Properties",
                  [&]() { doc.getSelectionService().selectCreature(&map, sp_pos); });
  verifyEntityCta(bk_pos, bk_id, "Properties",
                  [&]() { doc.getSelectionService().selectItem(&map, bk_pos, 0u); });

  // 3. Selection -> Tile Properties Item Focus Sync Fix (same-tile focus switching + local click + Move Up)
  sel_settings.use_pixel_perfect = true;
  doc.getSelectionService().clear();
  doc.getSelectionService().selectItem(&map, bp_pos, 0u); // backpack
  renderAtSize(kWide);
  require(bt.getSelectedTarget().instance_id == bp_id,
          "WaveB Sync: clicking backpack must focus backpack");

  // Pixel-Perfect click on ground on the EXACT SAME tile -> must switch focus to ground!
  doc.getSelectionService().clear();
  doc.getSelectionService().selectGround(&map, bp_pos);
  renderAtSize(kWide);
  require(bt.getSelectedTarget().instance_id == bp_gnd_id,
          "WaveB Sync: pixel-perfect clicking ground on SAME tile must switch focus to ground");

  // Click backpack on canvas again on SAME tile -> must switch focus back to backpack!
  doc.getSelectionService().clear();
  doc.getSelectionService().selectItem(&map, bp_pos, 0u);
  renderAtSize(kWide);
  require(bt.getSelectedTarget().instance_id == bp_id,
          "WaveB Sync: clicking backpack on SAME tile must switch focus back to backpack");

  // Local in-panel click on stacked sword (row 2) must stay local without mutating SelectionService
  ImGuiWindow *stack_list = findWin("##BrowseTileStackList");
  require(stack_list != nullptr, "WaveB: ##BrowseTileStackList exists");
  const float row_stride =
      TileStackVisuals::kRowHeight + ImGui::GetStyle().ItemSpacing.y;
  const float stack_x = stack_list->InnerRect.Min.x + 60.0f;
  const float sword_row_y =
      stack_list->DC.CursorStartPos.y + row_stride * 2.0f + 19.0f;
  clickAt(kWide, stack_x, sword_row_y);
  // Render extra frames with repeated setSelection(&sel) to confirm zero reset/feedback loop
  renderAtSize(kWide);
  renderAtSize(kWide);
  require(bt.getSelectedTarget().instance_id == bp_sword_id &&
              doc.getSelectionService().isItemSelected(bp_pos, 0u) &&
              !doc.getSelectionService().isItemSelected(bp_pos, 1u),
          "WaveB Sync: in-panel row click must focus sword locally without mutating SelectionService");

  // Right-click sword -> Move Up via PPM context menu moves sword to index 0 AND keeps focus pinned on sword!
  const float menu_h =
      ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
  ImGuiWindow *sword_popup = openPopupAt(kWide, stack_x, sword_row_y);
  require(sword_popup != nullptr, "WaveB Sync: PPM on stacked sword opens menu");
  // Last 3 menu items are Move Up, Move Down, Delete
  clickAt(kWide, (sword_popup->InnerRect.Min.x + sword_popup->InnerRect.Max.x) * 0.5f,
          sword_popup->DC.CursorMaxPos.y - menu_h * 2.5f);
  renderAtSize(kWide);
  require(bp_tile->getItem(0)->getInstanceId() == bp_sword_id &&
              bt.getSelectedTarget().instance_id == bp_sword_id,
          "WaveB Sync: internal Move Up must reorder stack and preserve focus without snapping back");
  require(!doc.undo().empty() && bp_tile->getItem(0)->getInstanceId() == bp_id,
          "WaveB Sync: Undo must revert internal Move Up");

  // 4. Tile Properties PPM Context Menu Dispatch via MapContextActionDispatcher
  //    + inline TileIndicatorType Waypoint/Town rows
  renderAtSize(kWide);
  stack_list = findWin("##BrowseTileStackList");
  require(stack_list != nullptr, "WaveB PPM: ##BrowseTileStackList exists");
  const float gnd_row_y = stack_list->DC.CursorStartPos.y + 19.0f;
  ImGuiWindow *row_popup = openPopupAt(kWide, stack_x, gnd_row_y);
  require(row_popup != nullptr,
          "WaveB PPM: right-clicking row in Tile Properties must open context menu");
  // Ground menu: [0] Properties..., sep, [1] Select RAW, [2] Select Ground Brush
  clickAt(kWide, (row_popup->InnerRect.Min.x + row_popup->InnerRect.Max.x) * 0.5f,
          row_popup->DC.CursorStartPos.y + menu_h * 2.5f + 8.0f);
  require(brush_ctrl.getCurrentBrush() == gb_ptr,
          "WaveB PPM: Select Ground Brush in Tile Properties must dispatch to MapContextActionDispatcher");

  // Right-click inline Waypoint row (below 3 item rows + hairline separator) -> Copy Name
  const float sp_y = ImGui::GetStyle().ItemSpacing.y;
  const float wp_inline_y =
      stack_list->DC.CursorStartPos.y + row_stride * 3.0f + sp_y * 3.0f +
      TileEntitiesSection::kMarkerRowH * 0.5f;
  ImGuiWindow *wp_popup = openPopupAt(kWide, stack_x, wp_inline_y);
  require(wp_popup != nullptr,
          "WaveB Markers: inline Waypoint row with TileIndicatorType must open PPM menu in Tile Properties");
  clickAt(kWide, (wp_popup->InnerRect.Min.x + wp_popup->InnerRect.Max.x) * 0.5f,
          wp_popup->DC.CursorStartPos.y + menu_h * 0.5f);
  require(std::string_view(ImGui::GetClipboardText()) == "Showcase Center",
          "WaveB Markers: Copy Name on inline Waypoint row must copy waypoint name");

  // 5. Inline Creature & Spawn row single-click selection in Tile Properties
  doc.getSelectionService().clear();
  doc.getSelectionService().selectGround(&map, sp_pos);
  renderAtSize(kWide);
  stack_list = findWin("##BrowseTileStackList");
  const float cr_inline_y =
      stack_list->DC.CursorStartPos.y + row_stride * 1.0f + sp_y * 3.0f +
      TileEntitiesSection::kEntityRowH * 0.5f;
  const float sp_inline_y =
      cr_inline_y + TileEntitiesSection::kEntityRowH + sp_y;
  clickAt(kWide, stack_x, cr_inline_y);
  require(bt.getSelectedTarget().kind == PropertyTargetKind::Creature &&
              bt.getSelectedTarget().instance_id == cr_id,
          "WaveB Entities: single-clicking Creature row in Tile Properties must focus Creature");
  clickAt(kWide, stack_x, sp_inline_y);
  require(bt.getSelectedTarget().kind == PropertyTargetKind::Spawn &&
              bt.getSelectedTarget().instance_id == sp_id,
          "WaveB Entities: single-clicking Spawn row in Tile Properties must focus Spawn");

  // Internal Delete via Items Header trash button deletes Spawn & advances focus cleanly
  ImGuiWindow *stack_pane = findWin("##BrowseTileStackPane");
  require(stack_pane != nullptr, "Round5 #3 Delete: stack pane exists");
  const float hdr_h_del = std::max(30.0f, ImGui::GetFrameHeight() + 7.0f);
  const float del_btn_sz = std::max(22.0f, hdr_h_del - 8.0f);
  clickAt(kWide, stack_pane->InnerRect.Max.x - 8.0f - del_btn_sz * 0.5f,
          stack_pane->InnerRect.Min.y + hdr_h_del * 0.5f);
  renderAtSize(kWide);
  require(!sp_tile->hasSpawn() && bt.getSelectedTarget().isValid() &&
              bt.getSelectedTarget().kind != PropertyTargetKind::Spawn,
          "Round5 #3 Delete: Items Header trash button must delete selected Spawn and advance focus");
  require(!doc.undo().empty() && sp_tile->hasSpawn(),
          "Round5 #3 Delete: Undo must restore deleted Spawn");

  // Regression #2: Inline Rotate-to edit in TileEntityInspector must absorb
  // SelectionService revision bump so local focus stays pinned on chair (no snap-back to sword)
  {
    const Position rot_pos{22, 10, 7};
    Tile *rot_tile = map.getOrCreateTile(rot_pos);
    rot_tile->setGround(fx.makeItem(100));
    rot_tile->addItem(fx.makeItem(1650)); // idx 0: rotatable chair (1650 <-> 1651)
    rot_tile->addItem(fx.makeItem(2376)); // idx 1: sword (topmost)
    const uint64_t chair_id = rot_tile->getItem(0)->getInstanceId();
    const uint64_t sword_id = rot_tile->getItem(1)->getInstanceId();

    doc.getSelectionService().clear();
    doc.getSelectionService().selectTile(&map, rot_pos);
    renderAtSize(kWide);
    require(bt.getSelectedTarget().instance_id == sword_id,
            "WaveB Fix2: whole-tile selection starts focused on topmost sword");

    // Focus chair locally (row 1 inside ##BrowseTileStackList)
    stack_list = findWin("##BrowseTileStackList");
    require(stack_list != nullptr, "WaveB Fix2: stack list exists");
    clickAt(kWide, stack_list->InnerRect.Min.x + 60.0f,
            stack_list->DC.CursorStartPos.y + row_stride * 1.0f + 19.0f);
    renderAtSize(kWide);
    require(bt.getSelectedTarget().instance_id == chair_id,
            "WaveB Fix2: local click must focus chair");

    // Click 2nd Rotate-to variant tile (1651) in TileEntityInspector
    props_scroll = findWin("##BrowseTilePropsScroll");
    require(props_scroll != nullptr, "WaveB Fix2: props scroll exists");
    const float rot_x = props_scroll->DC.CursorStartPos.x + 82.0f + 32.0f + 4.0f + 16.0f;
    const float rot_y = props_scroll->DC.CursorStartPos.y + fh * 2.0f + 20.0f;
    clickAt(kWide, rot_x, rot_y);
    renderAtSize(kWide);
    renderAtSize(kWide);
    require(rot_tile->getItem(0)->getServerId() == 1651u,
            "WaveB Fix2: clicking 2nd Rotate-to tile must update chair server ID to 1651");
    require(bt.getSelectedTarget().instance_id == chair_id,
            "WaveB Fix2: inline Rotate-to commit must stay focused on chair without snapping back to sword");
    require(!doc.undo().empty() && rot_tile->getItem(0)->getServerId() == 1650u,
            "WaveB Fix2: Undo must restore original chair server ID");
  }

  std::cout
      << "[PASS] Wave B Hybrid A1+A3 Tile Properties (Narrow/Wide/Bottom-Dock, Light/Dark, Selection Sync, PPM, Markers)\n";

  PropertiesRound4UiTests::runAll(fx);
}

} // namespace PropertiesTilePropsUiTests
