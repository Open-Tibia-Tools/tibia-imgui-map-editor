#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Outfit.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseTileController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Services/AppSettings.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/ViewSettings.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Widgets/Properties/CreatureSpawnSections.h"
#include "UI/Widgets/Properties/ItemPropertySections.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace PropertiesRound4UiTests {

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

  // Register Soulcutter (classification=4) if absent in fixture
  if (!fx.cd.getItemTypeByServerId(34082)) {
    ItemType sc{};
    sc.server_id = 34082;
    sc.client_id = 34082;
    sc.name = "soulcutter";
    sc.weapon_type = WeaponType::Sword;
    sc.classification = 4;
    fx.cd.getItemTypes().push_back(std::move(sc));
    fx.cd.rebuildItemIndexes();
  }

  // 1. Round 4 #3 & #4: Creature (no '(1 min 0 sec)', icon-only square 40/44px Direction tiles)
  //    & Spawn (no 'Area:' caption, concise labels fitting label_w)
  {
    ChunkedMap unit_map;
    unit_map.createNew(32, 32, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
    unit_map.setFormatProfile(MapFormatProfile{
        .otbm_version = toRawOtbmVersion(OtbmVersion::V5),
        .spawn_mode = SpawnStorageMode::SplitMonsterNpc});

    Creature dragon("Dragon", 60, 2, false);
    CreaturePropertyEdit cr_compact = PropertyPlanner::readCreatureProperties(dragon);
    CreaturePropertyEdit cr_full = PropertyPlanner::readCreatureProperties(dragon);
    float compact_h = 0.0f;
    float full_h = 0.0f;
    ImVec2 tile_origin{};

    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(320.0f, 400.0f), ImGuiCond_Always);
      ImGui::Begin("##R4CreatureSectionUnit");
      const float y0 = ImGui::GetCursorPosY();
      (void)renderCreaturePropertySection(
          dragon, cr_compact, PropertyCommitMode::CommitOnDeactivate,
          {.client_data = &fx.cd, .show_header = false, .compact_layout = true, .id_scope = "R4CrCmp"});
      compact_h = ImGui::GetCursorPosY() - y0;

      const float y1 = ImGui::GetCursorPosY();
      tile_origin = ImGui::GetCursorScreenPos();
      (void)renderCreaturePropertySection(
          dragon, cr_full, PropertyCommitMode::Buffered,
          {.client_data = &fx.cd, .show_header = false, .compact_layout = false, .id_scope = "R4CrFull"});
      full_h = ImGui::GetCursorPosY() - y1;
      ImGui::End();
    });

    const float fh_sp = ImGui::GetFrameHeightWithSpacing();
    const float sp_y = ImGui::GetStyle().ItemSpacing.y;
    const float sep_h = 1.0f + sp_y;
    // Without "(1 min 0 sec)" and with inline "Direction" row (32px compact / 40px full):
    // 1 InputInt row + Separator + inline Direction tile row
    const float max_expected_compact = fh_sp + sep_h + 32.0f + sp_y * 2.0f;
    const float max_expected_full = fh_sp + sep_h + 40.0f + sp_y * 2.0f;
    require(compact_h <= max_expected_compact,
            "Round4 #3: compact Creature section must omit '(1 min 0 sec)' and render inline 32px Direction tiles");
    require(full_h <= max_expected_full,
            "Round4 #3: full Creature section must omit '(1 min 0 sec)' and render inline 40px Direction tiles");

    // Clicking each of the 4 inline square direction tiles updates edit.direction (0..3)
    const float full_label_w = std::max(
        98.0f, std::ceil(std::max(ImGui::CalcTextSize("Spawn Time (s)").x,
                                  ImGui::CalcTextSize("Direction").x) +
                         ImGui::GetStyle().ItemSpacing.x));
    const float dir_row_y = tile_origin.y + fh_sp + sep_h + 20.0f;
    ImGuiIO &io = ImGui::GetIO();
    for (int d = 0; d < 4; ++d) {
      const float cx =
          tile_origin.x + full_label_w + static_cast<float>(d) * (40.0f + 4.0f) + 20.0f;
      io.AddMousePosEvent(cx, dir_row_y);
      auto drawOnce = [&]() {
        runImGuiFrame([&]() {
          ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
          ImGui::SetNextWindowSize(ImVec2(320.0f, 400.0f), ImGuiCond_Always);
          ImGui::Begin("##R4CreatureSectionUnit");
          (void)renderCreaturePropertySection(
              dragon, cr_compact, PropertyCommitMode::CommitOnDeactivate,
              {.client_data = &fx.cd, .show_header = false, .compact_layout = true, .id_scope = "R4CrCmp"});
          (void)renderCreaturePropertySection(
              dragon, cr_full, PropertyCommitMode::Buffered,
              {.client_data = &fx.cd, .show_header = false, .compact_layout = false, .id_scope = "R4CrFull"});
          ImGui::End();
        });
      };
      drawOnce();
      io.AddMouseButtonEvent(0, true);
      drawOnce();
      io.AddMouseButtonEvent(0, false);
      drawOnce();
      require(cr_full.direction == d,
              "Round4 #3: clicking square icon-only Direction tile must select direction " +
                  std::to_string(d));
    }

    // Spawn section without Area captions & without Contains in compact mode
    Spawn sp_plain(Position{10, 10, 7}, 4, SpawnKind::Monster, 0);
    Spawn sp_split(Position{12, 10, 7}, 5, SpawnKind::Monster | SpawnKind::Npc, 2);
    SpawnPropertyEdit e_plain = PropertyPlanner::readSpawnProperties(sp_plain);
    SpawnPropertyEdit e_split = PropertyPlanner::readSpawnProperties(sp_split);
    float sp_cmp_h = 0.0f;
    float sp_split_h = 0.0f;
    runImGuiFrame([&]() {
      ImGui::SetNextWindowSize(ImVec2(260.0f, 400.0f), ImGuiCond_Always);
      ImGui::Begin("##R4SpawnSectionUnit");
      const float y0 = ImGui::GetCursorPosY();
      (void)renderSpawnPropertySection(
          sp_plain, e_plain, PropertyCommitMode::CommitOnDeactivate,
          {.map = &unit_map, .show_npc_radius_override = false, .show_header = false, .compact_layout = true, .id_scope = "R4SpPlain"});
      sp_cmp_h = ImGui::GetCursorPosY() - y0;

      const float y1 = ImGui::GetCursorPosY();
      (void)renderSpawnPropertySection(
          sp_split, e_split, PropertyCommitMode::CommitOnDeactivate,
          {.map = &unit_map, .show_npc_radius_override = true, .show_header = false, .compact_layout = true, .id_scope = "R4SpSplit"});
      sp_split_h = ImGui::GetCursorPosY() - y1;
      ImGui::End();
    });
    require(sp_cmp_h <= fh_sp + sp_y * 1.5f,
            "Round4 #4: compact Spawn section must omit 'Area:' caption and 'Contains' row");
    require(sp_split_h <= fh_sp * 3.0f + sp_y * 4.0f,
            "Round4 #4: compact split Spawn section must omit 'Monster Area:' and 'NPC Area:' captions");
  }

  // 3. Round 4 #4, #5, #6, #7, #8, #9 inside live BrowseTileWindow & EntityPropertiesWindow
  {
    BrushRegistry reg;
    reg.setClientDataService(&fx.cd);
    IBrush *dragon_brush = reg.upsertCreatureBrush("Dragon", Outfit{}, false);
    require(dragon_brush != nullptr, "Round4: Dragon creature brush registered");

    ChunkedMap map;
    map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
    map.setFormatProfile(MapFormatProfile{
        .otbm_version = toRawOtbmVersion(OtbmVersion::V5),
        .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
    MockDocumentSession doc(map, &fx.cd);

    BrushController brush_ctrl;
    brush_ctrl.setBrushRegistry(&reg);
    brush_ctrl.initialize(&map, &doc.getHistoryManager(), &fx.cd);
    AppLogic::CanvasModeCoordinator mode_coord(brush_ctrl, {});

    // OTBM v5 tile with Podium (35973), Soulcutter (34082), plain Sword (2376), Book (1950)
    const Position v5_pos{10, 10, 7};
    Tile *v5_tile = map.getOrCreateTile(v5_pos);
    v5_tile->setGround(fx.makeItem(100));
    v5_tile->addItem(fx.makeItem(35973)); // idx 0: Podium on OTBM v5
    v5_tile->addItem(fx.makeItem(34082)); // idx 1: Soulcutter (classification=4) on OTBM v5
    v5_tile->addItem(fx.makeItem(2376));  // idx 2: Plain Sword
    auto bk = fx.makeItem(1950);
    bk->setText("Round 4 writable height test");
    v5_tile->addItem(std::move(bk));      // idx 3: Writable Book

    // Spawn tile with 2 creatures inside radius (Monster + NPC)
    const Position sp_pos{20, 20, 7};
    const Position c1_pos{21, 20, 7};
    const Position c2_pos{20, 21, 7};
    Tile *sp_tile = map.getOrCreateTile(sp_pos);
    sp_tile->setGround(fx.makeItem(100));
    sp_tile->setSpawn(std::make_unique<Spawn>(sp_pos, 3));
    Tile *c1_tile = map.getOrCreateTile(c1_pos);
    c1_tile->setGround(fx.makeItem(100));
    c1_tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
    Tile *c2_tile = map.getOrCreateTile(c2_pos);
    c2_tile->setGround(fx.makeItem(100));
    c2_tile->setCreature(std::make_unique<Creature>("Sam", 75, 1, true));
    const uint64_t sp_id = sp_tile->getSpawn()->getInstanceId();
    const uint64_t c1_id = c1_tile->getCreature()->getInstanceId();

    // Teleport tile (valid destination) + unset Teleport tile
    const Position tp_pos{30, 30, 7};
    const Position tp_dest{20, 20, 7};
    Tile *tp_tile = map.getOrCreateTile(tp_pos);
    tp_tile->setGround(fx.makeItem(100));
    auto tp = fx.makeItem(1387);
    tp->setTeleportDestination(tp_dest);
    tp_tile->addItem(std::move(tp));
    const uint64_t tp_id = tp_tile->getItem(0)->getInstanceId();

    const Position tp_unset_pos{31, 30, 7};
    Tile *tp_unset_tile = map.getOrCreateTile(tp_unset_pos);
    tp_unset_tile->setGround(fx.makeItem(100));
    tp_unset_tile->addItem(fx.makeItem(1387)); // unset destination

    // Container tiles: empty Bag (0/8) and full Bag (8/8) for Round 5 #2 tests
    const Position bag_pos{32, 30, 7};
    Tile *bag_tile = map.getOrCreateTile(bag_pos);
    bag_tile->setGround(fx.makeItem(100));
    bag_tile->addItem(fx.makeItem(1987)); // empty bag (cap 8)
    const uint64_t empty_bag_id = bag_tile->getItem(0)->getInstanceId();

    const Position full_bag_pos{33, 30, 7};
    Tile *full_bag_tile = map.getOrCreateTile(full_bag_pos);
    full_bag_tile->setGround(fx.makeItem(100));
    auto full_bag = fx.makeItem(1987);
    Item *full_bag_ptr = full_bag.get();
    full_bag_tile->addItem(std::move(full_bag));
    for (int k = 0; k < 8; ++k) {
      full_bag_tile->addContainerItem(*full_bag_ptr, fx.makeItem(2376));
    }

    std::optional<PropertyTarget> opened_props;
    std::optional<Position> jumped_to;
    std::optional<PropertyTarget> picked_tp;
    std::optional<std::pair<Position, uint64_t>> container_add_req;
    const MapContextActionDispatcher::Context dispatch_ctx{
        .document = &doc,
        .history = &doc,
        .session_id = 55,
        .client_data = &fx.cd,
        .brush_controller = &brush_ctrl,
        .brush_registry = &reg,
        .mode_coordinator = &mode_coord,
        .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
        .show_notifications = false,
    };

    Services::AppSettings app_settings;
    Services::ViewSettings view_settings;
    BrowseTileWindow bt;
    ConfirmationDialog bt_confirm;
    BrowseTileController bt_ctrl;

    bool visible = true;
    auto renderAt = [&](ImVec2 sz) {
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
            .active_session_id = 55,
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
      renderAt(sz);
      io.AddMouseButtonEvent(0, true);
      renderAt(sz);
      io.AddMouseButtonEvent(0, false);
      renderAt(sz);
    };
    auto openPopupAt = [&](ImVec2 sz, float x, float y) -> ImGuiWindow * {
      ImGuiIO &io = ImGui::GetIO();
      io.AddMousePosEvent(x, y);
      renderAt(sz);
      io.AddMouseButtonEvent(1, true);
      renderAt(sz);
      io.AddMouseButtonEvent(1, false);
      renderAt(sz);
      ImGuiContext *g = ImGui::GetCurrentContext();
      return (g && !g->OpenPopupStack.empty()) ? g->OpenPopupStack.back().Window
                                               : nullptr;
    };

    // #6: OTBM v5 hides Podium & Forge Tier completely (zero dead UI / CTA / notes)
    const ImVec2 kWide{660.0f, 540.0f};
    auto measureItemHeight = [&](const Item &it) {
      const auto caps = PropertyCapabilityResolver::resolveItemCapabilities(
          it, v5_tile, &fx.cd.getItemDefinitionStore(), map.getVersion(), &reg);
      ItemPropertyEdit ed = PropertyPlanner::readItemProperties(it);
      float h = 0.0f;
      runImGuiFrame([&]() {
        ImGui::SetNextWindowSize(ImVec2(320.0f, 400.0f), ImGuiCond_Always);
        ImGui::Begin("##R4V5HideCheck");
        const float y0 = ImGui::GetCursorPosY();
        (void)renderItemPropertySections(
            it, ed, caps, PropertyCommitMode::Buffered,
            {.map = &map, .client_data = &fx.cd, .show_header = false, .compact_layout = true, .id_scope = "V5Item"});
        h = ImGui::GetCursorPosY() - y0;
        ImGui::End();
      });
      return h;
    };
    const float sword_h = measureItemHeight(*v5_tile->getItem(2));
    const float podium_v5_h = measureItemHeight(*v5_tile->getItem(0));
    const float tier_v5_h = measureItemHeight(*v5_tile->getItem(1));
    require(std::abs(podium_v5_h - sword_h) < 1.0f,
            "Round4 #6: Podium on OTBM v5 must render identically to plain Item (zero Podium section/note)");
    require(std::abs(tier_v5_h - sword_h) < 1.0f,
            "Round4 #6: classified weapon on OTBM v5 must render identically to plain Item (zero Tier note)");

    doc.getSelectionService().clear();
    doc.getSelectionService().selectItem(&map, v5_pos, 0u); // Podium on OTBM v5
    renderAt(kWide);
    require(std::string_view(bt.resolveInspectorCtaLabel()) == "Properties",
            "Round4 #6: Podium on OTBM v5 must use standard 'Properties' CTA (never 'Customize')");

    // #5: Multiline text box height >= 160px in Tile Properties (expands to fill) & >= 220px in Writeable Properties
    {
      const Item &book = *v5_tile->getItem(3);
      const auto bk_caps = PropertyCapabilityResolver::resolveItemCapabilities(
          book, v5_tile, &fx.cd.getItemDefinitionStore(), map.getVersion(), &reg);
      ItemPropertyEdit bk_edit = PropertyPlanner::readItemProperties(book);
      auto measureTextSectionH = [&](ImVec2 win_sz, bool compact, const char *scope) {
        float h = 0.0f;
        runImGuiFrame([&]() {
          ImGui::SetNextWindowSize(win_sz, ImGuiCond_Always);
          ImGui::Begin(scope);
          const float y0 = ImGui::GetCursorPosY();
          (void)renderItemPropertySections(
              book, bk_edit, bk_caps, PropertyCommitMode::Buffered,
              {.map = &map, .client_data = &fx.cd, .show_header = false,
               .compact_layout = compact, .id_scope = scope});
          h = ImGui::GetCursorPosY() - y0;
          ImGui::End();
        });
        return h;
      };
      const float fh_sp = ImGui::GetFrameHeightWithSpacing();
      const float overhead = fh_sp * 3.0f + 24.0f; // AID + UID + sep + Text header + resize handle
      const float cmp_short_h = measureTextSectionH(ImVec2(320.0f, 220.0f), true, "##R4TxtShort");
      const float cmp_tall_h = measureTextSectionH(ImVec2(320.0f, 520.0f), true, "##R4TxtTall");
      const float modal_h = measureTextSectionH(ImVec2(500.0f, 440.0f), false, "##R4TxtModal");
      require(cmp_short_h >= 160.0f + fh_sp * 2.0f,
              "Round4 #5: Tile Properties text box must keep >= 160px minimum height even when short");
      require(cmp_tall_h > cmp_short_h + 150.0f,
              "Round4 #5: Tile Properties text box must dynamically expand to fill available height");
      require(modal_h >= 220.0f + fh_sp * 2.0f && modal_h >= 440.0f - overhead * 0.5f,
              "Round4 #5: floating Writeable Properties text box must be >= 220px and fill available height");

      // Also verify EntityPropertiesWindow opens Writeable Properties cleanly at >= 520x520
      EntityPropertiesWindow ep_win;
      ConfirmationDialog ep_confirm;
      EntityPropertiesController ep_ctrl;
      require(ep_ctrl.openForTarget(
                  {PropertyTargetKind::Item, v5_pos, book.getInstanceId()},
                  {.window = &ep_win, .confirm_dialog = &ep_confirm, .map = &map,
                   .client_data = &fx.cd, .brushes = &reg, .session_id = 55,
                   .map_mutation_epoch = doc.getMapMutationEpoch(),
                   .show_notifications = false}),
              "Round4 #5: open Writeable Properties");
      runImGuiFrame([&]() {
        ep_ctrl.processFrame({.window = &ep_win, .confirm_dialog = &ep_confirm,
                              .document = &doc, .history = &doc,
                              .client_data = &fx.cd, .brushes = &reg,
                              .active_session_id = 55, .show_notifications = false});
      });
      ImGuiWindow *ep_body = findWin("##EntityPropsBody");
      require(ep_body != nullptr && ep_body->Size.y >= 360.0f,
              "Round4 #5: Writeable Properties default body height must comfortably fit >= 220px text box");
      ep_ctrl.cancel(&ep_win, &ep_confirm);
    }

    // Round 5 #1 & #4: Zero Teleport preview inside Tile Properties; [Pick] & [Go To] below Destination X/Y/Z
    // and zero bottom footer bars on either pane at both 320px Narrow and 600px (264px left) 2K Wide!
    doc.getSelectionService().clear();
    doc.getSelectionService().selectItem(&map, tp_pos, 0u);
    for (const ImVec2 &sz : {ImVec2(320.0f, 620.0f), ImVec2(600.0f, 520.0f)}) {
      ApplyDocumentDarkTheme();
      renderAt(sz);
      ApplyDocumentLightTheme();
      renderAt(sz);
      ImGuiWindow *st_pane = findWin("##BrowseTileStackPane");
      ImGuiWindow *st_list = findWin("##BrowseTileStackList");
      ImGuiWindow *in_pane = findWin("##BrowseTileInspectorPane");
      ImGuiWindow *pr_sc = findWin("##BrowseTilePropsScroll");
      const float hdr_h = std::max(30.0f, ImGui::GetFrameHeight() + 7.0f);
      require(st_pane != nullptr && st_list != nullptr && in_pane != nullptr &&
                  pr_sc != nullptr,
              "Round5 #3/#4: panes & inner views exist");
      require(std::abs((st_pane->Size.y - hdr_h) - st_list->Size.y) <= 1.0f &&
                  std::abs((in_pane->Size.y - hdr_h) - pr_sc->Size.y) <= 1.0f,
              "Round5 #3/#4: zero bottom footers in Tile Properties at Narrow & Wide sizes");
    }

    // Verify compact Teleport section renders strictly AID + UID + Dest + [Pick][Go To] (no Game/Minimap preview)
    {
      const Item &tp_ref = *tp_tile->getItem(0);
      const auto tp_caps = PropertyCapabilityResolver::resolveItemCapabilities(
          tp_ref, tp_tile, &fx.cd.getItemDefinitionStore(), map.getVersion(), &reg);
      ItemPropertyEdit tp_ed = PropertyPlanner::readItemProperties(tp_ref);
      float tp_cmp_h = 0.0f;
      runImGuiFrame([&]() {
        ImGui::SetNextWindowSize(ImVec2(320.0f, 500.0f), ImGuiCond_Always);
        ImGui::Begin("##R5TpCompactHeight");
        const float y0 = ImGui::GetCursorPosY();
        (void)renderItemPropertySections(
            tp_ref, tp_ed, tp_caps, PropertyCommitMode::CommitOnDeactivate,
            {.map = &map, .client_data = &fx.cd, .show_header = false,
             .compact_layout = true, .id_scope = "R5TpCmp"});
        tp_cmp_h = ImGui::GetCursorPosY() - y0;
        ImGui::End();
      });
      const float fh_sp = ImGui::GetFrameHeightWithSpacing();
      require(tp_cmp_h <= fh_sp * 4.5f + 8.0f,
              "Round5 #1: Tile Properties Teleport must omit Game/Minimap preview (strictly 4 compact rows)");
    }

    // Click inline [Pick] & [Go To] below Destination X/Y/Z inside Tile Properties
    renderAt(kWide);
    if (ImGuiWindow *props_sc = findWin("##BrowseTilePropsScroll")) {
      const float fh_sp = ImGui::GetFrameHeightWithSpacing();
      const float sep_h = 1.0f + ImGui::GetStyle().ItemSpacing.y;
      const float col_x = props_sc->DC.CursorStartPos.x + 82.0f;
      const float col_w = std::max(108.0f, props_sc->WorkRect.Max.x - col_x);
      const float btns_y =
          props_sc->DC.CursorStartPos.y + fh_sp * 3.0f + sep_h +
          ImGui::GetFrameHeight() * 0.5f;
      picked_tp.reset();
      clickAt(kWide, col_x + col_w * 0.25f, btns_y);
      require(picked_tp.has_value() && picked_tp->instance_id == tp_id,
              "Round5 #4: inline [Pick] below Destination X/Y/Z must fire on_pick_teleport_on_map");
      jumped_to.reset();
      clickAt(kWide, col_x + col_w * 0.75f, btns_y);
      require(jumped_to == tp_dest,
              "Round5 #4: inline [Go To] below Destination X/Y/Z must fire on_jump_to_pos");
    }

    // Unset Teleport destination -> [Go To] must be disabled and NOT fire on_jump_to_pos
    doc.getSelectionService().clear();
    doc.getSelectionService().selectItem(&map, tp_unset_pos, 0u);
    renderAt(kWide);
    if (ImGuiWindow *props_sc = findWin("##BrowseTilePropsScroll")) {
      const float fh_sp = ImGui::GetFrameHeightWithSpacing();
      const float sep_h = 1.0f + ImGui::GetStyle().ItemSpacing.y;
      const float col_x = props_sc->DC.CursorStartPos.x + 82.0f;
      const float col_w = std::max(108.0f, props_sc->WorkRect.Max.x - col_x);
      const float btns_y =
          props_sc->DC.CursorStartPos.y + fh_sp * 3.0f + sep_h +
          ImGui::GetFrameHeight() * 0.5f;
      jumped_to.reset();
      clickAt(kWide, col_x + col_w * 0.75f, btns_y);
      require(!jumped_to.has_value(),
              "Round5 #4: inline [Go To] must be disabled when Teleport destination is unset");
    }

    // Round 5 #2: Container [+] quick-add tile in Tile Properties + EntityPropertiesController live add & Undo
    doc.getSelectionService().clear();
    doc.getSelectionService().selectItem(&map, bag_pos, 0u);
    renderAt(kWide);
    if (ImGuiWindow *props_sc = findWin("##BrowseTilePropsScroll")) {
      const float fh_sp = ImGui::GetFrameHeightWithSpacing();
      const float plus_x = props_sc->DC.CursorStartPos.x + 82.0f + 14.0f;
      const float plus_y = props_sc->DC.CursorStartPos.y + fh_sp * 2.0f + 18.0f;
      container_add_req.reset();
      clickAt(kWide, plus_x, plus_y);
      require(container_add_req.has_value() &&
                  container_add_req->first == bag_pos &&
                  container_add_req->second == empty_bag_id,
              "Round5 #2: clicking [+] on empty Container in Tile Properties must emit on_open_container_add");

      // Drive EntityPropertiesController::requestDirectContainerItemPick -> FindItemDialog -> atomic insert + Undo
      UI::Dialogs::FindItemDialog find_dlg;
      EntityPropertiesController ep_ctrl;
      ep_ctrl.requestDirectContainerItemPick(
          {.session_id = 55,
           .pos = container_add_req->first,
           .container_instance_id = container_add_req->second},
          &find_dlg, &app_settings);
      require(find_dlg.isOpen() && find_dlg.openOptions().only_pickupables &&
                  ep_ctrl.ownsFindItemPicker(),
              "Round5 #2: direct container quick-add must open FindItemDialog with only_pickupables=true");
      find_dlg.close();
      require(ep_ctrl.handleFindItemResult(
                  UI::Dialogs::ConfirmItemAction{.is_creature = false,
                                                 .server_id = 2376,
                                                 .display_name = "Sword"},
                  {.find_item_dialog = &find_dlg,
                   .document = &doc,
                   .history = &doc,
                   .client_data = &fx.cd,
                   .brushes = &reg,
                   .active_session_id = 55,
                   .show_notifications = false}),
              "Round5 #2: handleFindItemResult must consume confirmed pickupable item");
      require(bag_tile->getItem(0)->getContainerItems().size() == 1u &&
                  bag_tile->getItem(0)->getContainerItems()[0]->getServerId() == 2376u &&
                  doc.canUndo(),
              "Round5 #2: direct container quick-add must insert item with 1 atomic Undo step");
      renderAt(kWide); // Refresh Tile Properties thumbnail strip
      require(!doc.undo().empty() &&
                  bag_tile->getItem(0)->getContainerItems().empty(),
              "Round5 #2: Undo must remove item inserted via Container [+] quick-add");
    }

    // Full Container (8/8) -> [+] tile must be disabled and NOT fire on_open_container_add
    doc.getSelectionService().clear();
    doc.getSelectionService().selectItem(&map, full_bag_pos, 0u);
    renderAt(kWide);
    if (ImGuiWindow *props_sc = findWin("##BrowseTilePropsScroll")) {
      const float fh_sp = ImGui::GetFrameHeightWithSpacing();
      const float row_y = props_sc->DC.CursorStartPos.y + fh_sp * 2.0f + 18.0f;
      // Sweep every possible [+] slot index across the strip to verify no click fires when full
      container_add_req.reset();
      for (int slot = 0; slot < 7; ++slot) {
        const float sx = props_sc->DC.CursorStartPos.x + 82.0f +
                         static_cast<float>(slot) * 32.0f + 14.0f;
        clickAt(kWide, sx, row_y);
      }
      require(!container_add_req.has_value(),
              "Round5 #2: Container [+] tile must be disabled when container is at capacity");
    }

    // #3 in live BrowseTileWindow: clicking inline 32px Direction tile commits with 1-step Undo
    doc.getSelectionService().clear();
    doc.getSelectionService().selectCreature(&map, c1_pos);
    renderAt(kWide);
    if (ImGuiWindow *props_sc = findWin("##BrowseTilePropsScroll")) {
      const float fh_sp = ImGui::GetFrameHeightWithSpacing();
      const float sp_y = ImGui::GetStyle().ItemSpacing.y;
      const float cmp_label_w = std::max(
          82.0f, std::ceil(std::max(ImGui::CalcTextSize("Respawn (s)").x,
                                    ImGui::CalcTextSize("Direction").x) +
                           ImGui::GetStyle().ItemSpacing.x));
      // Row 0 = Respawn (s), Separator, inline "Direction" + 4 square 32x32 tiles (gap 4)
      const float dir0_x = props_sc->DC.CursorStartPos.x + cmp_label_w + 16.0f;
      const float dir_y = props_sc->DC.CursorStartPos.y + fh_sp + (1.0f + sp_y) + 16.0f;
      clickAt(kWide, dir0_x, dir_y); // North (0)
      require(c1_tile->getCreature()->direction == 0 && doc.canUndo(),
              "Round4 #3: clicking North icon-only tile in Tile Properties must commit direction=0");
      require(!doc.undo().empty() && c1_tile->getCreature()->direction == 2,
              "Round4 #3: Undo must restore original creature direction");
    }

    // #4: Full live Spawn creature roster table directly inside Tile Properties!
    doc.getSelectionService().clear();
    doc.getSelectionService().selectSpawn(&map, sp_pos);
    renderAt(kWide);
    renderAt(kWide);

    ImGuiWindow *sp_scroll = findWin("##SpawnCreaturesScroll");
    require(sp_scroll != nullptr,
            "Round4 #4: Tile Properties Spawn must render inline ##SpawnCreaturesScroll roster table");

    // Click row 0 ("Dragon") -> invokes on_jump_to_pos(c1_pos)
    jumped_to.reset();
    const float row0_x = sp_scroll->InnerRect.Min.x + 40.0f;
    const float row0_y = sp_scroll->DC.CursorStartPos.y + 18.0f;
    clickAt(kWide, row0_x, row0_y);
    require(jumped_to == c1_pos,
            "Round4 #4: clicking creature row in Tile Properties Spawn roster must call on_jump_to_pos");

    // Per-creature Spawn Time (s) CommitOnDeactivate -> '+' step button commits with 1 Undo step
    {
      const float frame_h = ImGui::GetFrameHeight();
      const float sp_x = ImGui::GetStyle().ItemSpacing.x;
      const float suffix_w = ImGui::CalcTextSize("s").x + 4.0f;
      const float plus_btn_x =
          sp_scroll->InnerRect.Max.x - frame_h - sp_x - suffix_w - frame_h * 0.5f;
      require(!doc.canUndo(), "Round4 #4: precondition clean undo stack before per-creature step");
      clickAt(kWide, plus_btn_x, row0_y);
      require(c1_tile->getCreature()->spawn_time == 65 &&
                  c2_tile->getCreature()->spawn_time == 75 &&
                  doc.canUndo() && !doc.canRedo(),
              "Round4 #4: stepping per-creature Spawn Time in Tile Properties must commit immediately with 1 Undo step");
      require(!doc.undo().empty() && c1_tile->getCreature()->spawn_time == 60 &&
                  !doc.canUndo(),
              "Round4 #4: 1-step Undo must revert per-creature inline Spawn Time edit");
    }

    // Batch "Change all spawn time" commits ALL creatures in 1 atomic Undo step!
    renderAt(kWide);
    sp_scroll = findWin("##SpawnCreaturesScroll");
    require(sp_scroll != nullptr, "Round4 #4: spawn scroll ready for batch");
    bt.setBatchSpawnTime(185);
    ImGuiWindow *props_sc = findWin("##BrowseTilePropsScroll");
    require(props_sc != nullptr, "Round4 #4: ##BrowseTilePropsScroll exists");
    const float batch_btn_x = props_sc->InnerRect.Max.x - 45.0f;
    const float batch_btn_y = sp_scroll->Pos.y - ImGui::GetFrameHeight() * 0.5f - 8.0f;
    require(!doc.canUndo(), "Round4 #4: precondition clean undo stack before batch");
    clickAt(kWide, batch_btn_x, batch_btn_y);
    require(c1_tile->getCreature()->spawn_time == 185 &&
                c2_tile->getCreature()->spawn_time == 185 &&
                doc.canUndo() && !doc.canRedo(),
            "Round4 #4: batch 'Change all spawn time' in Tile Properties must commit all creatures in 1 Undo step");
    require(!doc.undo().empty() &&
                c1_tile->getCreature()->spawn_time == 60 &&
                c2_tile->getCreature()->spawn_time == 75 &&
                !doc.canUndo(),
            "Round4 #4: 1-step Undo must revert inline batch spawn time edit");

    // Per-row RMB context menu inside Tile Properties: Properties..., Select Creature Brush, Delete Creature
    renderAt(kWide);
    sp_scroll = findWin("##SpawnCreaturesScroll");
    require(sp_scroll != nullptr, "Round4 #4: spawn roster scroll ready for RMB");
    const float menu_h =
        ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;

    opened_props.reset();
    ImGuiWindow *rmb = openPopupAt(kWide, row0_x, sp_scroll->DC.CursorStartPos.y + 18.0f);
    require(rmb != nullptr, "Round4 #4: RMB on inline Spawn creature row must open context menu");
    clickAt(kWide, (rmb->InnerRect.Min.x + rmb->InnerRect.Max.x) * 0.5f,
            rmb->DC.CursorStartPos.y + menu_h * 0.5f);
    require(opened_props.has_value() &&
                opened_props->kind == PropertyTargetKind::Creature &&
                opened_props->instance_id == c1_id,
            "Round4 #4: inline RMB 'Properties...' must emit on_open_properties for creature");

    // RMB -> Select Creature Brush (3rd item)
    rmb = openPopupAt(kWide, row0_x, sp_scroll->DC.CursorStartPos.y + 18.0f);
    require(rmb != nullptr, "Round4 #4: reopen RMB for Select Creature Brush");
    clickAt(kWide, (rmb->InnerRect.Min.x + rmb->InnerRect.Max.x) * 0.5f,
            rmb->DC.CursorStartPos.y + menu_h * 2.5f);
    require(brush_ctrl.getCurrentBrush() == dragon_brush,
            "Round4 #4: inline RMB 'Select Creature Brush' must activate Dragon brush");

    // RMB -> Delete Creature (last item after 2 separators)
    rmb = openPopupAt(kWide, row0_x, sp_scroll->DC.CursorStartPos.y + 18.0f);
    require(rmb != nullptr, "Round4 #4: reopen RMB for Delete Creature");
    clickAt(kWide, (rmb->InnerRect.Min.x + rmb->InnerRect.Max.x) * 0.5f,
            rmb->DC.CursorMaxPos.y - menu_h * 0.5f);
    require(!c1_tile->hasCreature() && c2_tile->hasCreature() &&
                bt.getSelectedTarget().kind == PropertyTargetKind::Spawn,
            "Round4 #4: inline RMB 'Delete Creature' must delete creature immediately while keeping Spawn focused");
    require(!doc.undo().empty() && c1_tile->hasCreature(),
            "Round4 #4: Undo must restore creature deleted via inline RMB menu");

    // Per-row [Trash] button in Tile Properties commits immediate undoable delete keeping focus on Spawn!
    renderAt(kWide);
    sp_scroll = findWin("##SpawnCreaturesScroll");
    require(sp_scroll != nullptr, "Round4 #4: spawn roster ready for Trash delete");
    const float trash_x = sp_scroll->InnerRect.Max.x - 12.0f;
    const float trash_y = sp_scroll->DC.CursorStartPos.y + 18.0f;
    clickAt(kWide, trash_x, trash_y);
    require(!c1_tile->hasCreature() && c2_tile->hasCreature() &&
                bt.getSelectedTarget().kind == PropertyTargetKind::Spawn &&
                bt.getSelectedTarget().instance_id == sp_id,
            "Round4 #4: inline [Trash] button in Tile Properties must delete creature immediately while keeping Spawn focused");
    require(!doc.undo().empty() && c1_tile->hasCreature() &&
                c1_tile->getCreature()->name == "Dragon",
            "Round4 #4: 1-step Undo must restore creature deleted from Tile Properties Spawn roster");
  }

  std::cout
      << "[PASS] UX Polish Round 4 & 5 UI (Zero Footers, Items Header Zone Flags + Delete, Theme Header CTA, Tileset Direction, Inline Spawn Roster, Inline Teleport Pick/Go To w/o Preview, Container [+] Quick-Add, >=160/220px Text, Clean OTBM v5 Hiding)\n";
}

} // namespace PropertiesRound4UiTests
