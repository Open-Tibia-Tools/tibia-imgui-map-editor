#pragma once

#include "Core/SlotStyle.h"
#include "Core/ThemeType.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Properties/PropertyTypes.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Widgets/Properties/ContainerGridWidget.h"
#include "UI/Widgets/Properties/SpawnCreaturesPanel.h"
#include "UI/Windows/BrowseTile/BrowseTileFrameChrome.h"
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
}

} // namespace PropertiesMicroPolishTests
