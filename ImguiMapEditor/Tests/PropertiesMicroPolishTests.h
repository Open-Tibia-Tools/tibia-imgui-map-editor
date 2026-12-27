#pragma once

#include "Core/SlotStyle.h"
#include "Core/ThemeType.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseTileController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Services/AppSettings.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/ViewSettings.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Widgets/Properties/ContainerGridWidget.h"
#include "UI/Widgets/Properties/SpawnCreaturesPanel.h"
#include "UI/Windows/BrowseTile/BrowseTileFrameChrome.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include <array>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>

namespace PropertiesMicroPolishTests {

namespace detail {

[[nodiscard]] inline int countVerticesWithColor(const ImDrawList &dl,
                                                int start_vtx,
                                                ImU32 color) noexcept {
  int count = 0;
  for (int i = start_vtx; i < dl.VtxBuffer.Size; ++i) {
    if (dl.VtxBuffer[i].col == color) {
      ++count;
    }
  }
  return count;
}

[[nodiscard]] inline bool isTooltipActiveThisFrame() noexcept {
  ImGuiContext *g = ImGui::GetCurrentContext();
  if (!g) {
    return false;
  }
  for (ImGuiWindow *w : g->Windows) {
    if (w && (w->Flags & ImGuiWindowFlags_Tooltip) != 0 &&
        w->LastFrameActive == g->FrameCount) {
      return true;
    }
  }
  return false;
}

} // namespace detail

inline void runAll() {
  using namespace MapEditor;
  using namespace MapEditor::Core;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services::Properties;
  using namespace MapEditor::UI;
  using namespace MapEditor::UI::Properties;
  using PropertiesUiTestSupport::PropertiesTestFixture;
  using PropertiesUiTestSupport::require;
  using TestHarness::runImGuiFrame;
  using TestHarness::ScopedHeadlessImGui;

  ScopedHeadlessImGui imgui(ImVec2(1024.0f, 768.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  PropertiesTestFixture fx;
  {
    ItemType long_item{};
    long_item.server_id = 4444;
    long_item.client_id = 4444;
    long_item.name = "ceremonial ornate golden dragon trophy";
    fx.cd.getItemTypes().push_back(std::move(long_item));
    fx.cd.rebuildItemIndexes();
  }

  constexpr std::array<ThemeType, 2> kThemes{
      ThemeType::DocumentLight,
      ThemeType::DocumentDark,
  };

  // 1. ContainerGridWidget outer header & grid card rounding respects SlotStyle
  //    (Rounded -> 3px rounded corners > 4 fill verts; Sunken -> 0px sharp quad == 4 verts)
  {
    auto bp = fx.makeItem(1988);
    for (const ThemeType theme : kThemes) {
      ApplyTheme(theme);
      auto measureCardFillVerts = [&](SlotStyle style, bool show_header) {
        int grid_verts = 0;
        int hdr_verts = 0;
        runImGuiFrame([&]() {
          ScopedSlotStyle guard(style);
          ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
          ImGui::SetNextWindowSize(ImVec2(320.0f, 360.0f), ImGuiCond_Always);
          ImGui::Begin("##MPContainerRounding");
          const ImVec4 grid_sentinel(0.13f, 0.27f, 0.41f, 1.0f);
          const ImU32 grid_col = ImGui::ColorConvertFloat4ToU32(grid_sentinel);
          const ImU32 hdr_col = ImGui::ColorConvertFloat4ToU32(
              SemanticColors::FieldTint(SemanticColors::INFO, 0.24f));
          ImGui::PushStyleColor(ImGuiCol_ChildBg, grid_sentinel);
          ImDrawList *dl = ImGui::GetWindowDrawList();
          const int v0 = dl->VtxBuffer.Size;
          (void)renderContainerGrid(
              *bp, {.client_data = &fx.cd},
              {.panel_index = 0u,
               .show_header = show_header,
               .is_container_active = true,
               .active_slot_index = std::nullopt,
               .allow_copy_paste = false,
               .capacity_override = 4u,
               .id_scope = show_header ? "MPCGridHdr" : "MPCGridNoHdr"});
          grid_verts = detail::countVerticesWithColor(*dl, v0, grid_col);
          hdr_verts = detail::countVerticesWithColor(*dl, v0, hdr_col);
          ImGui::PopStyleColor(1);
          ImGui::End();
        });
        return std::pair{hdr_verts, grid_verts};
      };

      const auto [r_hdr, r_grid] = measureCardFillVerts(SlotStyle::Rounded, true);
      const auto [s_hdr, s_grid] = measureCardFillVerts(SlotStyle::Sunken, true);
      require(r_hdr > 4 && r_grid > 4,
              "MicroPolish: ContainerGridWidget outer header & grid must have rounded corners in Rounded mode");
      require(s_hdr == 4 && s_grid == 4,
              "MicroPolish: ContainerGridWidget outer header & grid must be sharp 0px quads in Sunken mode");

      const auto [r_nh_hdr, r_nh_grid] =
          measureCardFillVerts(SlotStyle::Rounded, false);
      const auto [s_nh_hdr, s_nh_grid] =
          measureCardFillVerts(SlotStyle::Sunken, false);
      require(r_nh_hdr == 0 && s_nh_hdr == 0 && r_nh_grid > 4 && s_nh_grid == 4,
              "MicroPolish: Headerless ContainerGridWidget must switch between rounded and 0px sharp corners");
    }
  }

  // 2. BrowseTileFrameChrome::renderInspectorHeader clipped-title mouse-hover tooltip
  //    (shows on clipped title hover, stays hidden when mouse is away / on unclipped short title)
  {
    ChunkedMap map;
    map.createNew(32, 32, 1098);
    const Position pos{4, 4, 7};
    Tile *tile = map.getOrCreateTile(pos);
    tile->setGround(fx.makeItem(100));
    tile->addItem(fx.makeItem(4444)); // long name
    tile->addItem(fx.makeItem(2376)); // short "sword"
    tile->setCreature(std::make_unique<Creature>(
        "Ancient Overlord Dragon Champion", 60, 2, false));

    const PropertyTarget long_item_tgt{PropertyTargetKind::Item, pos,
                                       tile->getItem(0)->getInstanceId(), {}};
    const PropertyTarget short_item_tgt{PropertyTargetKind::Item, pos,
                                        tile->getItem(1)->getInstanceId(), {}};
    const PropertyTarget long_cr_tgt{PropertyTargetKind::Creature, pos,
                                     tile->getCreature()->getInstanceId(), {}};

    const BrowseTile::ChromeRenderContext chrome_ctx{
        .map = &map,
        .tile = tile,
        .tile_pos = pos,
        .client_data = &fx.cd,
        .has_session = true,
    };

    ImGuiIO &io = ImGui::GetIO();
    for (const ThemeType theme : kThemes) {
      ApplyTheme(theme);
      auto runHeaderFrame = [&](const PropertyTarget &tgt, float hdr_w,
                                ImVec2 mouse_pos) {
        io.AddMousePosEvent(mouse_pos.x, mouse_pos.y);
        bool tip_active = false;
        runImGuiFrame([&]() {
          ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
          ImGui::SetNextWindowSize(ImVec2(hdr_w, 80.0f), ImGuiCond_Always);
          ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
          ImGui::Begin("##MPInspHeaderTip", nullptr,
                       ImGuiWindowFlags_NoDecoration);
          (void)BrowseTile::FrameChrome::renderInspectorHeader(
              chrome_ctx, tgt, {.can_open_properties = true}, hdr_w, 32.0f);
          tip_active = detail::isTooltipActiveThisFrame();
          ImGui::End();
          ImGui::PopStyleVar(1);
        });
        return tip_active;
      };

      // Settle window rect with mouse away -> keyboard focus must NOT trigger tooltip
      (void)runHeaderFrame(long_item_tgt, 190.0f, ImVec2(0.0f, 0.0f));
      require(!runHeaderFrame(long_item_tgt, 190.0f, ImVec2(0.0f, 0.0f)),
              "MicroPolish: clipped inspector header title must not show tooltip when mouse is away");

      // Hover clipped item title region -> tooltip opens
      (void)runHeaderFrame(long_item_tgt, 190.0f, ImVec2(82.0f, 56.0f));
      require(runHeaderFrame(long_item_tgt, 190.0f, ImVec2(82.0f, 56.0f)),
              "MicroPolish: hovering clipped item title in Inspector header must show full-title tooltip");

      // Hover clipped creature title region -> tooltip opens cleanly
      (void)runHeaderFrame(long_cr_tgt, 190.0f, ImVec2(82.0f, 56.0f));
      require(runHeaderFrame(long_cr_tgt, 190.0f, ImVec2(82.0f, 56.0f)),
              "MicroPolish: hovering clipped creature title in Inspector header must show full-title tooltip");

      // Hover short unclipped item title in wide header -> NO tooltip
      (void)runHeaderFrame(short_item_tgt, 380.0f, ImVec2(82.0f, 56.0f));
      require(!runHeaderFrame(short_item_tgt, 380.0f, ImVec2(82.0f, 56.0f)),
              "MicroPolish: unclipped short title in Inspector header must not show redundant tooltip");
    }
  }

  // 3. SpawnCreaturesPanel Trash button danger tint when enabled (live & buffered)
  //    + clean disabled live Trash (no DangerText) + neutral/theme Restore button
  {
    ChunkedMap map;
    map.createNew(32, 32, 1098);
    const Position cpos{6, 6, 7};
    Tile *ctile = map.getOrCreateTile(cpos);
    ctile->setGround(fx.makeItem(100));
    ctile->setCreature(std::make_unique<Creature>("Sam", 60, 2, true));

    for (const ThemeType theme : kThemes) {
      ApplyTheme(theme);
      const ImU32 danger_txt =
          ImGui::ColorConvertFloat4ToU32(SemanticColors::DangerText());

      auto probeRoster = [&](SpawnPropertyEdit &edit, PropertyCommitMode mode,
                             const char *scope) {
        int32_t batch_t = 60;
        int danger_verts = 0;
        runImGuiFrame([&]() {
          ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
          ImGui::SetNextWindowSize(ImVec2(320.0f, 240.0f), ImGuiCond_Always);
          ImGui::Begin(scope);
          (void)renderSpawnCreaturesPanel(
              edit, batch_t, mode,
              {.map = &map, .client_data = &fx.cd, .compact_layout = true,
               .id_scope = scope});
          ImGui::End();
          ImGuiContext *g = ImGui::GetCurrentContext();
          for (ImGuiWindow *w : g->Windows) {
            if (w && w->Name &&
                std::string_view(w->Name).find("##SpawnCreaturesScroll") !=
                    std::string_view::npos &&
                w->LastFrameActive == g->FrameCount && w->DrawList) {
              danger_verts =
                  detail::countVerticesWithColor(*w->DrawList, 0, danger_txt);
            }
          }
        });
        return danger_verts;
      };

      // Live mode, enabled Trash on NPC row -> DangerText present on Trash icon
      SpawnPropertyEdit live_enabled{};
      live_enabled.creature_edits.push_back(
          {.pos = cpos, .instance_id = ctile->getCreature()->getInstanceId(),
           .name = "Sam", .is_npc = true, .spawn_time = 60,
           .original_spawn_time = 60});
      require(probeRoster(live_enabled, PropertyCommitMode::CommitOnDeactivate,
                          "##MPSpawnLiveOn") > 0,
              "MicroPolish: enabled live Spawn Trash button must tint icon with SC::DangerText()");

      // Live mode, disabled Trash (instance_id == 0) on NPC row -> zero DangerText
      SpawnPropertyEdit live_disabled{};
      live_disabled.creature_edits.push_back(
          {.pos = cpos, .instance_id = 0u, .name = "Sam", .is_npc = true,
           .spawn_time = 60, .original_spawn_time = 60});
      require(probeRoster(live_disabled, PropertyCommitMode::CommitOnDeactivate,
                          "##MPSpawnLiveOff") == 0,
              "MicroPolish: disabled live Spawn Trash button must not force SC::DangerText()");

      // Buffered mode, unmarked NPC row -> DangerText present on mark-delete Trash icon
      SpawnPropertyEdit buf_unmarked = live_enabled;
      require(probeRoster(buf_unmarked, PropertyCommitMode::Buffered,
                          "##MPSpawnBufTrash") > 0,
              "MicroPolish: buffered Spawn mark-delete Trash button must tint icon with SC::DangerText()");

      // Buffered mode, marked-for-delete row -> Restore button renders cleanly in Light & Dark
      SpawnPropertyEdit buf_marked = live_enabled;
      buf_marked.creature_edits[0].marked_for_delete = true;
      require(probeRoster(buf_marked, PropertyCommitMode::Buffered,
                          "##MPSpawnBufRestore") > 0,
              "MicroPolish: buffered marked-for-delete Spawn row with Restore button must render cleanly");
    }
  }

  std::cout
      << "[PASS] Micro-Polish (SlotStyle Container Card Rounding, Clipped Inspector Title Tooltip, Spawn Trash Danger Tint)\n";

  // 4. Wave R3 Regressions: Container UID swap/reuse, External Container Sync Guard,
  //    Generalized Switch Guard & Narrow Teleport Pick, BrowseTileController warnings/sync/delete-safety
  {
    using namespace MapEditor::Presentation;
    using PropertiesUiTestSupport::MockDocumentSession;
    using PropertiesUiTestSupport::sendKey;

    ChunkedMap map;
    map.createNew(64, 64, 1098);
    MockDocumentSession doc(map, &fx.cd);

    const Position pos_a{6, 6, 7};
    const Position pos_b{14, 14, 7};
    const Position pos_unrel{25, 25, 7};
    const Position pos_walk{8, 8, 7};
    map.getOrCreateTile(pos_walk)->setGround(fx.makeItem(100));
    Tile *t_unrel = map.getOrCreateTile(pos_unrel);
    t_unrel->setGround(fx.makeItem(100));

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
    t_a->addItem(fx.makeItem(2376)); // stacked sword idx 1
    t_a->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));

    const uint64_t bp_id = t_a->getItem(0)->getInstanceId();
    const uint64_t sword_a_id = t_a->getItem(1)->getInstanceId();
    const uint64_t cr_a_id = t_a->getCreature()->getInstanceId();

    PropertyUniquenessIndex uid_index;
    uid_index.rebuild(map);
    doc.setUniquenessIndex(&uid_index);

    EntityPropertiesWindow win;
    ConfirmationDialog confirm;
    UI::Dialogs::FindItemDialog find_dlg;
    EntityPropertiesController ctrl;
    std::optional<Position> jumped_to;

    auto epOpen = [&](PropertyTarget tgt) {
      return ctrl.openForTarget(
          tgt, {.window = &win, .confirm_dialog = &confirm,
                .find_item_dialog = &find_dlg, .map = &map,
                .client_data = &fx.cd, .brushes = &fx.brushes,
                .uniqueness_index = &uid_index, .session_id = 301,
                .map_mutation_epoch = doc.getMapMutationEpoch(),
                .show_notifications = false});
    };
    auto epProc = [&]() {
      return EntityPropertiesController::ProcessContext{
          .window = &win, .confirm_dialog = &confirm,
          .find_item_dialog = &find_dlg, .document = &doc, .history = &doc,
          .client_data = &fx.cd, .brushes = &fx.brushes,
          .uniqueness_index = &uid_index, .active_session_id = 301,
          .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
          .show_notifications = false};
    };
    auto tapPopupBtn = [&](auto &&step_fn, int right_steps) {
      auto tap = [&](ImGuiKey k) {
        sendKey(k, true); step_fn();
        sendKey(k, false); step_fn();
      };
      tap(ImGuiKey_LeftArrow);
      tap(ImGuiKey_LeftArrow);
      for (int i = 0; i < right_steps; ++i) tap(ImGuiKey_RightArrow);
      tap(ImGuiKey_Space);
    };
    auto stepEp = [&]() { runImGuiFrame([&]() { ctrl.processFrame(epProc()); }); };
    auto pressEsc = [&](auto &&step_fn) {
      sendKey(ImGuiKey_Escape, true); step_fn();
      sendKey(ImGuiKey_Escape, false);
    };

    // 4a. Intra-container UID swap (A: 5000->5001, B: 5001->5000) -> ZERO warnings
    require(epOpen({PropertyTargetKind::Item, pos_a, bp_id}), "R3: open bp for UID swap");
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::SelectSlot, 0, 0}}, epProc());
    ctrl.getItemEditMutable().unique_id = 5001;
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::SelectSlot, 0, 1}}, epProc());
    ctrl.getItemEditMutable().unique_id = 5000;
    ctrl.handleWindowAction({.commit_requested = true}, epProc());
    require(!confirm.isOpen() && !ctrl.isOpen() &&
                t_a->getItem(0)->getContainerItems()[0]->getUniqueId() == 5001u &&
                t_a->getItem(0)->getContainerItems()[1]->getUniqueId() == 5000u &&
                uid_index.countOccurrences(5000) == 1u &&
                uid_index.countOccurrences(5001) == 1u,
            "R3 #2-wiring: intra-container UID swap must produce zero false-positive warnings");

    // 4b. Intra-container UID reuse (A: 5001->0, new child B: 5001) -> ZERO warnings
    require(epOpen({PropertyTargetKind::Item, pos_a, bp_id}), "R3: open bp for UID reuse");
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::SelectSlot, 0, 0}}, epProc());
    ctrl.getItemEditMutable().unique_id = 0;
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::AddAtSlot, 0, 2}}, epProc());
    find_dlg.close();
    require(ctrl.handleFindItemResult(
                UI::Dialogs::ConfirmItemAction{.is_creature = false,
                                               .server_id = 2376,
                                               .display_name = "Sword"},
                epProc()),
            "R3 #2-wiring: add new child inside backpack");
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::SelectSlot, 0, 2}}, epProc());
    ctrl.getItemEditMutable().unique_id = 5001;
    ctrl.handleWindowAction({.commit_requested = true}, epProc());
    require(!confirm.isOpen() && !ctrl.isOpen() &&
                t_a->getItem(0)->getContainerItems()[0]->getUniqueId() == 0u &&
                t_a->getItem(0)->getContainerItems()[2]->getUniqueId() == 5001u,
            "R3 #2-wiring: intra-container UID reuse onto new child must produce zero warnings");

    // 4c. Genuine intra-container duplicate & external conflict STILL warn
    require(epOpen({PropertyTargetKind::Item, pos_a, bp_id}), "R3: open bp for dup check");
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::SelectSlot, 0, 0}}, epProc());
    ctrl.getItemEditMutable().unique_id = 5000; // duplicates child 1 inside same container
    ctrl.handleWindowAction({.commit_requested = true}, epProc());
    stepEp();
    require(confirm.isOpen() && confirm.getTitle() == "Duplicate Unique ID",
            "R3 #2-wiring: genuine intra-container duplicate UID must still warn");
    pressEsc(stepEp);
    ctrl.getItemEditMutable().unique_id = 6000; // conflicts externally with pos_b
    ctrl.handleWindowAction({.commit_requested = true}, epProc());
    stepEp();
    require(confirm.isOpen() && confirm.getExtraActionLabel() == "Go To Conflict",
            "R3 #2-wiring: external map UID conflict from container must warn with Go To Conflict");
    jumped_to.reset();
    tapPopupBtn(stepEp, 1); // middle button: Go To Conflict
    require(jumped_to == pos_b && ctrl.isOpen(),
            "R3 #2-wiring: Go To Conflict from container must jump to pos_b");
    ctrl.cancel(&win, &confirm, &find_dlg);

    // 4d. External Container Subtree Mutation Guard (#3)
    require(epOpen({PropertyTargetKind::Item, pos_a, bp_id}), "R3 #3: open clean container");
    stepEp();
    t_a->addContainerItem(*t_a->getItem(0), fx.makeItem(2148, 7));
    doc.bumpEpoch();
    stepEp();
    require(!confirm.isOpen() && !ctrl.hasPendingExternalConflict() &&
                ctrl.getContainerSession().getWorkingRoot()->getContainerItems().size() == 4u,
            "R3 #3: clean container must auto-reload external changes without prompt");

    ctrl.getItemEditMutable().action_id = 777;
    t_a->getItem(0)->mutableContainerItems()[0]->setActionId(333);
    doc.bumpEpoch();
    stepEp();
    require(confirm.isOpen() && ctrl.hasPendingExternalConflict() &&
                confirm.getTitle() == "External Container Changes" &&
                confirm.getConfirmLabel() == "Reload External" &&
                confirm.getExtraActionLabel() == "Keep & Overwrite" &&
                confirm.getCancelLabel() == "Cancel",
            "R3 #3: dirty container must prompt on external subtree mutation");
    pressEsc(stepEp);
    require(!ctrl.isOpen() && !confirm.isOpen() &&
                t_a->getItem(0)->getActionId() == 0u &&
                t_a->getItem(0)->getContainerItems()[0]->getActionId() == 333u,
            "R3 #3: Cancel on external container conflict must close without overwriting");

    require(epOpen({PropertyTargetKind::Item, pos_a, bp_id}), "R3 #3: reopen for Reload");
    ctrl.getItemEditMutable().action_id = 888;
    t_a->getItem(0)->setActionId(222);
    doc.bumpEpoch();
    stepEp();
    require(confirm.isOpen() && ctrl.hasPendingExternalConflict(), "R3 #3: prompt opened");
    tapPopupBtn(stepEp, 0); // Reload External
    require(ctrl.isOpen() && !confirm.isOpen() && ctrl.getItemEdit().action_id == 222,
            "R3 #3: Reload External must reload live container and discard local edits");

    ctrl.getItemEditMutable().action_id = 999;
    t_a->getItem(0)->setActionId(444);
    doc.bumpEpoch();
    stepEp();
    require(confirm.isOpen() && ctrl.hasPendingExternalConflict(), "R3 #3: prompt opened for Keep");
    tapPopupBtn(stepEp, 1); // Keep & Overwrite
    require(ctrl.isOpen() && !confirm.isOpen() && ctrl.getItemEdit().action_id == 999,
            "R3 #3: Keep & Overwrite must preserve local edit without closing");
    ctrl.handleWindowAction({.commit_requested = true}, epProc());
    require(!ctrl.isOpen() && t_a->getItem(0)->getActionId() == 999u,
            "R3 #3: OK after Keep & Overwrite must commit user edit");

    // 4e. Generalized Switch Guard (Item/Creature/Container) + Narrow Teleport Pick (#6)
    require(epOpen({PropertyTargetKind::Item, pos_a, sword_a_id}), "R3 #6: open Item");
    ctrl.getItemEditMutable().unique_id = 6000;
    ctrl.handleWindowAction(
        {.open_entity_properties = PropertyTarget{PropertyTargetKind::Creature, pos_a, cr_a_id}},
        epProc());
    stepEp();
    require(confirm.isOpen() && confirm.getTitle() == "Unsaved Changes" &&
                confirm.getConfirmLabel() == "Save & Open",
            "R3 #6: switching from dirty non-container Item must show Unsaved Changes");
    tapPopupBtn(stepEp, 0); // Save & Open -> triggers DuplicateUniqueId warning
    stepEp();
    require(confirm.isOpen() && confirm.getTitle() == "Duplicate Unique ID" &&
                ctrl.getTarget().instance_id == sword_a_id,
            "R3 #6: Save & Open must run full validation warning pipeline before switching");
    tapPopupBtn(stepEp, 0); // Save Anyway -> commits & opens Creature
    require(ctrl.isOpen() && ctrl.getTarget().kind == PropertyTargetKind::Creature &&
                ctrl.getTarget().instance_id == cr_a_id &&
                t_a->getItem(1)->getUniqueId() == 6000u,
            "R3 #6: confirming warning after Save & Open must commit item and open target creature");

    ctrl.getCreatureEditMutable().spawn_time = 222;
    ctrl.handleWindowAction(
        {.open_entity_properties = PropertyTarget{PropertyTargetKind::Item, pos_a, sword_a_id}},
        epProc());
    stepEp();
    require(confirm.isOpen() && confirm.getTitle() == "Unsaved Changes",
            "R3 #6: switching from dirty Creature must show Unsaved Changes");
    tapPopupBtn(stepEp, 1); // Discard & Open
    require(ctrl.isOpen() && ctrl.getTarget().kind == PropertyTargetKind::Item &&
                t_a->getCreature()->spawn_time == 60,
            "R3 #6: Discard & Open on Creature must discard edit and switch to Item");

    t_a->setSpawn(std::make_unique<Spawn>(pos_a, 2));
    const uint64_t sp_a_id = t_a->getSpawn()->getInstanceId();
    require(epOpen({PropertyTargetKind::Spawn, pos_a, sp_a_id}), "R3 #6: open Spawn");
    ctrl.getSpawnEditMutable().radius = 5;
    ctrl.handleWindowAction(
        {.open_entity_properties = PropertyTarget{PropertyTargetKind::Item, pos_a, sword_a_id}},
        epProc());
    stepEp();
    require(confirm.isOpen() && confirm.getTitle() == "Unsaved Changes",
            "R3 #6: switching from dirty Spawn must show Unsaved Changes");
    tapPopupBtn(stepEp, 1); // Discard & Open
    require(ctrl.isOpen() && ctrl.getTarget().kind == PropertyTargetKind::Item &&
                t_a->getSpawn()->radius == 2,
            "R3 #6: Discard & Open on Spawn must discard edit and switch to Item");
    t_a->setSpawn(nullptr);

    t_a->addContainerItem(*t_a->getItem(0), fx.makeItem(1387)); // child idx 4: teleport
    require(epOpen({PropertyTargetKind::Item, pos_a, bp_id}), "R3 #6: open container with teleport");
    ctrl.handleWindowAction(
        {.container_action = {ContainerGridActionKind::SelectSlot, 0, 4}}, epProc());
    ctrl.getItemEditMutable().action_id = 50; // INVALID
    ctrl.startTeleportPicking();
    require(ctrl.handleTeleportPickClick(pos_walk, &map) &&
                ctrl.getItemEdit().teleport_dest == pos_walk,
            "R3 #6: narrow teleport pick must update teleport_dest");
    const Item *w_tp = ctrl.getContainerSession().getItemAt({4u});
    require(w_tp && w_tp->getTeleportDestination() != nullptr &&
                *w_tp->getTeleportDestination() == pos_walk &&
                w_tp->getActionId() == 0u,
            "R3 #6: handleTeleportPickClick must NOT flush unvalidated action_id=50 into working container");
    ctrl.handleWindowAction(
        {.open_entity_properties = PropertyTarget{PropertyTargetKind::Creature, pos_a, cr_a_id}},
        epProc());
    stepEp();
    require(confirm.isOpen() && confirm.getTitle() == "Unsaved Changes",
            "R3 #6: switching from dirty Container must show Unsaved Changes");
    ctrl.cancel(&win, &confirm, &find_dlg);
    stepEp(); // Drain pending ConfirmationDialog modal close in ImGui

    // 4f. BrowseTileController: unrelated-tile sync resilience (#15-sync), UID warning + Go To Conflict,
    //     and same-frame tile deletion survival (#1/#11)
    Services::AppSettings app_settings;
    Services::ViewSettings view_settings;
    BrowseTileWindow bt;
    ConfirmationDialog bt_confirm;
    BrowseTileController bt_ctrl;
    bool bt_vis = true;
    std::function<bool(const MapContextAction &)> custom_ctx_action;

    auto runBt = [&]() {
      runImGuiFrame([&]() {
        ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(620.0f, 520.0f), ImGuiCond_Always);
        bt_ctrl.processFrame({
            .window = &bt, .confirm_dialog = &bt_confirm, .document = &doc,
            .history = &doc, .client_data = &fx.cd, .brushes = &fx.brushes,
            .mutable_brushes = &fx.brushes, .app_settings = &app_settings,
            .view_settings = &view_settings, .uniqueness_index = &uid_index,
            .active_session_id = 301, .p_visible = &bt_vis,
            .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
            .on_context_action = custom_ctx_action,
            .show_notifications = false,
        });
      });
    };

    t_a->getItem(1)->setUniqueId(0);
    uid_index.onTileMutated(map, pos_a);
    doc.getSelectionService().clear();
    doc.getSelectionService().selectItem(&map, pos_a, 1u); // stacked sword
    runBt();
    require(bt.getSelectedTarget().instance_id == sword_a_id, "R3 bt: selected sword_a");

    ImGuiWindow *props_child = nullptr;
    for (ImGuiWindow *w : GImGui->Windows) {
      if (w && std::string_view(w->Name).find("##BrowseTilePropsScroll") !=
                   std::string_view::npos) {
        props_child = w;
        break;
      }
    }
    require(props_child != nullptr, "R3 bt: ##BrowseTilePropsScroll exists");
    const ImGuiID scope_id =
        ImHashStr("BrowseTileItemProps", 0, props_child->IDStack.back());
    const ImGuiID aid_id = ImHashStr("##ActionId", 0, scope_id);
    const ImGuiID uid_id = ImHashStr("##UniqueId", 0, scope_id);

    auto typeIntoField = [&](ImGuiID widget_id, const char *digits) {
      ImGui::FocusWindow(props_child);
      ImGui::ActivateItemByID(widget_id);
      runBt();
      sendKey(ImGuiKey_Backspace, true);
      runBt();
      sendKey(ImGuiKey_Backspace, false);
      runBt();
      for (const char *p = digits; *p != '\0'; ++p) {
        ImGui::GetIO().AddInputCharacter(static_cast<unsigned int>(*p));
        runBt();
      }
      sendKey(ImGuiKey_Enter, true);
      runBt();
      sendKey(ImGuiKey_Enter, false);
      runBt();
    };

    // Enter invalid Action ID = 50 -> validation error populates
    typeIntoField(aid_id, "50");
    require(bt.getItemEdit().action_id == 50 && bt.getValidation().hasErrors(),
            "R3 #15-sync: invalid AID 50 must display validation error");

    // Mutate UNRELATED tile -> edit buffer & validation MUST stay intact!
    t_unrel->addItem(fx.makeItem(2376));
    map.markChanged();
    doc.bumpEpoch();
    runBt();
    require(bt.getItemEdit().action_id == 50 && bt.getValidation().hasErrors(),
            "R3 #15-sync: unrelated tile mutation must NOT wipe in-progress edit or validation");

    // Mutate INSPECTED tile externally -> reloads edit buffer & clears validation!
    t_a->getItem(1)->setActionId(321);
    map.markChanged();
    doc.bumpEpoch();
    runBt();
    require(bt.getItemEdit().action_id == 321 && bt.getValidation().issues.empty(),
            "R3 #15-sync: mutation on inspected entity must reload edit buffer and clear validation");

    // Enter conflicting Unique ID = 6000 -> BrowseTileController surfaces DuplicateUniqueId + Go To Conflict
    typeIntoField(uid_id, "6000");
    require(bt_confirm.isOpen() && bt_ctrl.hasPendingWarning() &&
                bt_confirm.getExtraActionLabel() == "Go To Conflict" &&
                t_a->getItem(1)->getUniqueId() == 0u,
            "R3 #1: BrowseTileController must surface DuplicateUniqueId warning instead of swallowing it");

    jumped_to.reset();
    tapPopupBtn(runBt, 1); // Go To Conflict
    require(!bt_confirm.isOpen() && jumped_to == pos_b &&
                t_a->getItem(1)->getUniqueId() == 0u,
            "R3 #1: Go To Conflict in BrowseTileController must jump to pos_b without committing");

    typeIntoField(uid_id, "6000");
    require(bt_confirm.isOpen(), "R3 #1: warning re-opened");
    tapPopupBtn(runBt, 0); // Save Anyway
    require(!bt_confirm.isOpen() && t_a->getItem(1)->getUniqueId() == 6000u &&
                uid_index.countOccurrences(6000) == 2u,
            "R3 #1: Save Anyway in BrowseTileController must commit UID and update index");

    // Same-frame tile deletion survival between stack pane and inspector pane
    const Position del_pos{28, 28, 7};
    map.getOrCreateTile(del_pos)->setGround(fx.makeItem(100));
    doc.getSelectionService().clear();
    doc.getSelectionService().selectGround(&map, del_pos);
    runBt();
    require(bt.getCurrentPosition() == del_pos, "R3 delete-safe: inspecting del_pos");

    bool mid_frame_deleted = false;
    auto runDeleteFrame = [&]() {
      runImGuiFrame([&]() {
        ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(620.0f, 520.0f), ImGuiCond_Always);
        (void)bt.render(
            {.session_id = 301, .map = &map,
             .selection = &doc.getSelectionService(), .client_data = &fx.cd,
             .brushes = &fx.brushes, .app_settings = &app_settings,
             .view_settings = &view_settings,
             .map_mutation_epoch = doc.getMapMutationEpoch(),
             .has_session = true,
             .on_action = [&](const BrowseTileWindow::FrameAction &act) {
               if (act.delete_target.has_value()) {
                 map.removeTile(del_pos);
                 doc.getSelectionService().clear();
                 mid_frame_deleted = true;
               }
             }},
            &bt_vis);
      });
    };
    runDeleteFrame();
    ImGuiWindow *st_pane = nullptr;
    for (ImGuiWindow *w : GImGui->Windows) {
      if (w && std::string_view(w->Name).find("##BrowseTileStackPane") !=
                   std::string_view::npos) {
        st_pane = w;
        break;
      }
    }
    require(st_pane != nullptr, "R3 delete-safe: ##BrowseTileStackPane exists");
    const float hdr_h = std::max(30.0f, ImGui::GetFrameHeight() + 7.0f);
    const float btn_sz = std::max(22.0f, hdr_h - 8.0f);
    ImGuiIO &io = ImGui::GetIO();
    io.AddMousePosEvent(st_pane->InnerRect.Max.x - 8.0f - btn_sz * 0.5f,
                        st_pane->InnerRect.Min.y + hdr_h * 0.5f);
    runDeleteFrame();
    io.AddMouseButtonEvent(0, true);
    runDeleteFrame();
    io.AddMouseButtonEvent(0, false);
    runDeleteFrame();
    require(mid_frame_deleted && map.getTile(del_pos) == nullptr &&
                !bt.getCurrentPosition().isValid() &&
                !bt.getSelectedTarget().isValid(),
            "R3 delete-safe: mid-frame tile deletion between stack & inspector panes must survive cleanly");

    std::cout
        << "[PASS] Wave R3 Regressions (Container UID swap/reuse, External Sync Guard, Generalized Switch Guard, Narrow Teleport Pick, BrowseTileController warnings/sync/delete-safety)\n";
  }
}

} // namespace PropertiesMicroPolishTests
