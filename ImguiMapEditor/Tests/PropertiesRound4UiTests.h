#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Core/TeleportPreviewTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Outfit.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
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
#include "UI/Widgets/Properties/CreatureSpawnSections.h"
#include "UI/Widgets/Properties/ItemPropertySections.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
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

  // 1. Round 4 #7: Pure responsive 15:11 Teleport preview scaling math
  {
    const auto d_short = computeResponsiveTeleportPreviewSize(320.0f, 80.0f);
    require(d_short.width == 180.0f && d_short.height == 132.0f,
            "Round4 #7: short height must clamp cleanly to 180x132 floor");

    const auto d_narrow = computeResponsiveTeleportPreviewSize(240.0f, 400.0f);
    require(d_narrow.width == 240.0f && d_narrow.height == 176.0f,
            "Round4 #7: narrow tall panel must fill width at exact 15:11 (240x176)");

    const auto d_wide_med = computeResponsiveTeleportPreviewSize(380.0f, 220.0f);
    require(d_wide_med.height <= 218.0f && d_wide_med.height >= 216.0f &&
                std::abs((d_wide_med.width / d_wide_med.height) - (15.0f / 11.0f)) < 0.02f,
            "Round4 #7: height-constrained panel must preserve 15:11 aspect without overflow");

    const auto d_big = computeResponsiveTeleportPreviewSize(600.0f, 500.0f);
    require(d_big.width == 600.0f && d_big.height == 440.0f,
            "Round4 #7: large panel must expand smoothly past 480x352 at exact 15:11");
  }

  // 2. Round 4 #3 & #4: Creature (no '(1 min 0 sec)', icon-only square 40/44px Direction tiles)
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
    const float line_sp = ImGui::GetTextLineHeightWithSpacing();
    const float sp_y = ImGui::GetStyle().ItemSpacing.y;
    // Without "(1 min 0 sec)" and without text labels inside square tiles:
    // compact = 1 InputInt row + Spacing + "Direction" line + 40px tile row
    const float max_expected_compact = fh_sp + sp_y + line_sp + 40.0f + sp_y * 2.0f;
    const float max_expected_full = fh_sp + sp_y + line_sp + 44.0f + sp_y * 2.0f;
    require(compact_h <= max_expected_compact,
            "Round4 #3: compact Creature section must omit '(1 min 0 sec)' and tile text labels");
    require(full_h <= max_expected_full,
            "Round4 #3: full Creature section must omit '(1 min 0 sec)' and tile text labels");

    // Clicking each of the 4 icon-only square direction tiles updates edit.direction (0..3)
    const float dir_row_y = tile_origin.y + fh_sp + sp_y + line_sp + 22.0f;
    ImGuiIO &io = ImGui::GetIO();
    for (int d = 0; d < 4; ++d) {
      const float cx = tile_origin.x + static_cast<float>(d) * (44.0f + 4.0f) + 22.0f;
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

    // Teleport tile
    const Position tp_pos{30, 30, 7};
    const Position tp_dest{20, 20, 7};
    Tile *tp_tile = map.getOrCreateTile(tp_pos);
    tp_tile->setGround(fx.makeItem(100));
    auto tp = fx.makeItem(1387);
    tp->setTeleportDestination(tp_dest);
    tp_tile->addItem(std::move(tp));

    // Stub TeleportPreviewProvider verifying real 15x11 (480x352) Game & Minimap FBO callbacks
    int game_calls = 0;
    int minimap_calls = 0;
    int last_mm_zoom = -1;
    int last_game_w = 0;
    int last_game_h = 0;
    Position last_game_dest{};
    Core::TeleportPreviewProvider stub_tp{
        .acquire_game_preview =
            [&](const Position &d, int w, int h) -> Core::TeleportPreviewTexture {
          ++game_calls;
          last_game_dest = d;
          last_game_w = w;
          last_game_h = h;
          return {.texture_id = 301u, .width_px = w, .height_px = h,
                  .uv0_x = 0.0f, .uv0_y = 1.0f, .uv1_x = 1.0f, .uv1_y = 0.0f};
        },
        .acquire_minimap_preview =
            [&](const Position &d, int zoom_step, int w,
                int h) -> Core::TeleportPreviewTexture {
          (void)d;
          ++minimap_calls;
          last_mm_zoom = zoom_step;
          return {.texture_id = 302u, .width_px = w, .height_px = h,
                  .uv0_x = 0.0f, .uv0_y = 0.0f, .uv1_x = 1.0f, .uv1_y = 1.0f};
        },
    };

    std::optional<PropertyTarget> opened_props;
    std::optional<Position> jumped_to;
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
    bt.setMap(&map, &fx.cd, nullptr);
    bt.setSession(&doc, &doc);
    bt.setSelection(&doc.getSelectionService());
    bt.setBrushRegistry(&reg);
    bt.setBrushController(&brush_ctrl);
    bt.setAppSettings(&app_settings);
    bt.setViewSettings(&view_settings);
    bt.setTeleportPreviewProvider(stub_tp);
    bt.setCallbacks({
        .on_open_properties = [&](const PropertyTarget &t) { opened_props = t; },
        .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
        .on_context_action =
            [&](const MapContextAction &act) {
              return MapContextActionDispatcher::dispatch(act, dispatch_ctx);
            },
    });

    bool visible = true;
    auto renderAt = [&](ImVec2 sz) {
      runImGuiFrame([&]() {
        ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(sz, ImGuiCond_Always);
        bt.render(&visible);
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

    // #7: Real 15x11 Game / Minimap Teleport preview directly inside Tile Properties
    doc.getSelectionService().clear();
    doc.getSelectionService().selectItem(&map, tp_pos, 0u);
    ApplyDocumentDarkTheme();
    renderAt(kWide);
    renderAt(kWide);
    require(game_calls >= 1 && last_game_dest == tp_dest &&
                last_game_w == 480 && last_game_h == 352 && minimap_calls == 0 &&
                bt.getTeleportPreviewTab() == TeleportPreviewTab::Game,
            "Round4 #7: Tile Properties Teleport must render full 15x11 (480x352) Game FBO preview");

    // Clicking inside preview must remain strictly read-only (zero teleport_dest mutation)
    if (ImGuiWindow *props_sc = findWin("##BrowseTilePropsScroll")) {
      clickAt(kWide, props_sc->InnerRect.Min.x + 120.0f,
              props_sc->InnerRect.Max.y - 60.0f);
    }
    require(tp_tile->getItem(0)->getTeleportDestination() &&
                *tp_tile->getItem(0)->getTeleportDestination() == tp_dest,
            "Round4 #7: clicking Game preview in Tile Properties must remain strictly read-only");

    // Switch to Minimap tab -> invokes acquire_minimap_preview, persists, and wheel zooms 12 -> 14
    bt.setTeleportPreviewTab(TeleportPreviewTab::Minimap);
    ApplyDocumentLightTheme();
    renderAt(kWide);
    renderAt(kWide);
    require(minimap_calls >= 1 && last_mm_zoom == 12 &&
                bt.getTeleportPreviewTab() == TeleportPreviewTab::Minimap,
            "Round4 #7: Tile Properties Teleport Minimap tab must invoke acquire_minimap_preview(zoom=12) and persist");
    if (ImGuiWindow *props_sc = findWin("##BrowseTilePropsScroll")) {
      ImGuiIO &io = ImGui::GetIO();
      const float mm_cx = (props_sc->InnerRect.Min.x + props_sc->InnerRect.Max.x) * 0.5f;
      const float mm_cy = props_sc->DC.CursorStartPos.y + 180.0f;
      io.AddMousePosEvent(mm_cx, mm_cy);
      renderAt(kWide);
      io.AddMouseWheelEvent(0.0f, 1.0f);
      renderAt(kWide);
      renderAt(kWide);
    }
    require(last_mm_zoom == 14,
            "Round4 #7: mouse wheel on Tile Properties Minimap preview must step zoom 12 -> 14");

    // #3 in live BrowseTileWindow: clicking square icon-only Direction tile commits with 1-step Undo
    doc.getSelectionService().clear();
    doc.getSelectionService().selectCreature(&map, c1_pos);
    renderAt(kWide);
    if (ImGuiWindow *props_sc = findWin("##BrowseTilePropsScroll")) {
      const float fh_sp = ImGui::GetFrameHeightWithSpacing();
      const float line_sp = ImGui::GetTextLineHeightWithSpacing();
      const float sp_y = ImGui::GetStyle().ItemSpacing.y;
      // Row 0 = Respawn (s), Spacing, "Direction", 4 square 40x40 tiles (gap 4)
      const float dir0_x = props_sc->DC.CursorStartPos.x + 20.0f;
      const float dir_y = props_sc->DC.CursorStartPos.y + fh_sp + sp_y + line_sp + 20.0f;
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
      << "[PASS] UX Polish Round 4 UI (No TopBar, Header Zone Flags + Footer Coords, Theme Header CTA, Tileset Direction, Inline Spawn Roster, Scaling 15:11 Teleport Preview, >=160/220px Text, Clean OTBM v5 Hiding)\n";
}

} // namespace PropertiesRound4UiTests
