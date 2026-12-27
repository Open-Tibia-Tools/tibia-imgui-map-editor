#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/SlotStyle.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/AppSettings.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/ViewSettings.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Widgets/Properties/CompactItemSummarySections.h"
#include "UI/Widgets/Properties/ContainerGridWidget.h"
#include "UI/Widgets/Properties/CreatureSpawnSections.h"
#include "UI/Widgets/Properties/ItemPropertySections.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "UI/Widgets/Properties/SpawnCreaturesPanel.h"
#include "UI/Widgets/Properties/TileEntitiesSection.h"
#include "UI/Widgets/Properties/TileStackView.h"
#include "UI/Widgets/Properties/TileStackVisuals.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace PropertiesSlotStyleWave2Tests {

namespace detail {

struct DrawStats {
  int vtx_count = 0;
  std::vector<float> separator_ys;
};

[[nodiscard]] inline DrawStats inspectDrawRange(const ImDrawList &dl,
                                                int start_vtx,
                                                ImU32 sep_col,
                                                float min_sep_width = 80.0f) {
  DrawStats out{};
  out.vtx_count = dl.VtxBuffer.Size - start_vtx;
  // Each quad emitted by AddLine / AddRectFilled for a horizontal separator
  // produces consecutive vertices with ImGuiCol_Separator color spanning wide X.
  const int end_vtx = dl.VtxBuffer.Size;
  int i = start_vtx;
  while (i < end_vtx) {
    if (dl.VtxBuffer[i].col != sep_col) {
      ++i;
      continue;
    }
    float min_x = dl.VtxBuffer[i].pos.x;
    float max_x = min_x;
    float min_y = dl.VtxBuffer[i].pos.y;
    float max_y = min_y;
    int j = i + 1;
    while (j < end_vtx && dl.VtxBuffer[j].col == sep_col &&
           std::abs(dl.VtxBuffer[j].pos.y - min_y) <= 2.5f) {
      min_x = std::min(min_x, dl.VtxBuffer[j].pos.x);
      max_x = std::max(max_x, dl.VtxBuffer[j].pos.x);
      min_y = std::min(min_y, dl.VtxBuffer[j].pos.y);
      max_y = std::max(max_y, dl.VtxBuffer[j].pos.y);
      ++j;
    }
    if ((max_x - min_x) >= min_sep_width && (max_y - min_y) <= 2.5f) {
      const float mid_y = (min_y + max_y) * 0.5f;
      const bool dup = std::any_of(
          out.separator_ys.begin(), out.separator_ys.end(),
          [mid_y](float y) { return std::abs(y - mid_y) < 1.5f; });
      if (!dup) {
        out.separator_ys.push_back(mid_y);
      }
    }
    i = j;
  }
  std::sort(out.separator_ys.begin(), out.separator_ys.end());
  return out;
}

} // namespace detail

inline void runAll() {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Core;
  using namespace MapEditor::Domain;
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
    auto addIfMissing = [&](ItemType t) {
      if (!fx.cd.getItemTypeByServerId(t.server_id)) {
        fx.cd.getItemTypes().push_back(std::move(t));
      }
    };
    ItemType arch{};
    arch.server_id = 1220;
    arch.client_id = 1220;
    arch.name = "stone archway";
    arch.item_type = ItemTypeEnum::Door;
    addIfMissing(std::move(arch));

    ItemType vial{};
    vial.server_id = 2006;
    vial.client_id = 2006;
    vial.name = "vial";
    vial.group = ItemGroup::Fluid;
    addIfMissing(std::move(vial));

    ItemType amulet{};
    amulet.server_id = 2197;
    amulet.client_id = 2197;
    amulet.name = "stone skin amulet";
    amulet.charges = 5;
    addIfMissing(std::move(amulet));

    ItemType depot{};
    depot.server_id = 2589;
    depot.client_id = 2589;
    depot.name = "depot chest";
    depot.item_type = ItemTypeEnum::Depot;
    depot.volume = 30;
    addIfMissing(std::move(depot));

    ItemType depot_only{};
    depot_only.server_id = 2590;
    depot_only.client_id = 2590;
    depot_only.name = "depot locker";
    depot_only.item_type = ItemTypeEnum::Depot;
    depot_only.volume = 0;
    addIfMissing(std::move(depot_only));

    ItemType charged_tier{};
    charged_tier.server_id = 34085;
    charged_tier.client_id = 34085;
    charged_tier.name = "charged blade";
    charged_tier.weapon_type = WeaponType::Sword;
    charged_tier.classification = 4;
    charged_tier.charges = 10;
    addIfMissing(std::move(charged_tier));

    ItemType soulcutter{};
    soulcutter.server_id = 34082;
    soulcutter.client_id = 34082;
    soulcutter.name = "soulcutter";
    soulcutter.weapon_type = WeaponType::Sword;
    soulcutter.classification = 4;
    addIfMissing(std::move(soulcutter));

    ItemType podium{};
    podium.server_id = 35973;
    podium.client_id = 35973;
    podium.name = "podium of renown";
    podium.item_type = ItemTypeEnum::Podium;
    addIfMissing(std::move(podium));

    ItemType book{};
    book.server_id = 1950;
    book.client_id = 1950;
    book.name = "book";
    book.flags = ItemFlag::CanReadText | ItemFlag::CanWriteText | ItemFlag::Pickupable;
    book.maxTextLen = 512;
    addIfMissing(std::move(book));

    ItemType border_t{};
    border_t.server_id = 4542;
    border_t.client_id = 4542;
    border_t.name = "grass border";
    border_t.flags = ItemFlag::AlwaysOnBottom;
    border_t.always_on_top_order = 1;
    addIfMissing(std::move(border_t));

    fx.cd.rebuildItemIndexes();
  }

  BrushRegistry reg;
  reg.setClientDataService(&fx.cd);
  {
    auto wb = std::make_unique<WallBrush>("stone_wall", 1209u, reg);
    wb->addDoorItem(WallAlign::Horizontal,
                    DoorNode{.type = DoorType::Normal,
                             .alignment = WallAlign::Horizontal,
                             .items = {1209u},
                             .isOpen = false,
                             .isLocked = false});
    wb->addDoorItem(WallAlign::Horizontal,
                    DoorNode{.type = DoorType::Archway,
                             .alignment = WallAlign::Horizontal,
                             .items = {1220u},
                             .isOpen = true,
                             .isLocked = false});
    reg.addBrush(std::move(wb));
  }

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  MockDocumentSession doc(map, &fx.cd);

  const Position house_pos{10, 10, 7};
  auto house = std::make_unique<House>(1u);
  house->addTile(house_pos);
  map.addHouse(std::move(house));
  Tile *tile = map.getOrCreateTile(house_pos);
  tile->setHouseId(1u);
  tile->setGround(fx.makeItem(100));
  tile->addItem(fx.makeItem(4542)); // border
  tile->addItem(fx.makeItem(1650)); // rotatable chair
  tile->addItem(fx.makeItem(2376)); // plain sword
  auto bp = fx.makeItem(1988);
  Item *bp_ptr = bp.get();
  tile->addItem(std::move(bp));
  tile->addContainerItem(*bp_ptr, fx.makeItem(2148, 25));
  tile->setCreature(std::make_unique<Creature>("Amber", 60, 2, true));
  tile->setSpawn(std::make_unique<Spawn>(house_pos, 3));
  map.addWaypoint("Center WP", house_pos);
  map.addTown(1u, "Thais", house_pos);

  // 1. Unified Items list metrics + SlotStyle Rounded vs Sunken across ALL Wave 2 surfaces
  require(TileStackVisuals::kRowHeight == 38.0f &&
              TileEntitiesSection::kEntityRowH == 38.0f &&
              TileEntitiesSection::kMarkerRowH == 38.0f,
          "Wave2: Item, Creature, Spawn, Waypoint & Town rows must all share 38px height");
  require(TileStackVisuals::kIconBoxSize == 32.0f &&
              TileEntitiesSection::kEntityIconSz == 32.0f &&
              TileEntitiesSection::kMarkerIconSz == 32.0f,
          "Wave2: Item, Creature, Spawn, Waypoint & Town rows must all share 32x32 well box");

  for (const ThemeType theme :
       {ThemeType::DocumentLight, ThemeType::DocumentDark}) {
    ApplyTheme(theme);

    auto measureStyleVtx = [&](SlotStyle style) {
      struct Counts {
        int rotate = 0;
        int direction = 0;
        int prop_hdr = 0;
        int spawn_hdr = 0;
        int cont_grid = 0;
        int compact_cont = 0;
        int spawn_roster = 0;
        int row_chrome_sel = 0;
        int row_chrome_border_sel = 0;
        int row_well = 0;
        int full_stack = 0;
      } c{};

      const Item &chair = *tile->getItem(1);
      const auto chair_caps = PropertyCapabilityResolver::resolveItemCapabilities(
          chair, tile, &fx.cd.getItemDefinitionStore(), map.getVersion(), &reg);
      ItemPropertyEdit chair_edit = PropertyPlanner::readItemProperties(chair);

      const auto bp_caps = PropertyCapabilityResolver::resolveItemCapabilities(
          *bp_ptr, tile, &fx.cd.getItemDefinitionStore(), map.getVersion(), &reg);
      ItemPropertyEdit bp_edit = PropertyPlanner::readItemProperties(*bp_ptr);

      const Creature &cr = *tile->getCreature();
      CreaturePropertyEdit cr_edit = PropertyPlanner::readCreatureProperties(cr);

      const Spawn &sp = *tile->getSpawn();
      SpawnPropertyEdit sp_edit = PropertyPlanner::readSpawnProperties(sp);
      sp_edit.creature_edits.push_back(
          {.pos = house_pos,
           .instance_id = cr.getInstanceId(),
           .name = "Amber",
           .is_npc = true,
           .spawn_time = 60,
           .original_spawn_time = 60});
      int32_t batch_t = 60;
      TileStackView stack_view;

      runImGuiFrame([&]() {
        ScopedSlotStyle guard(style);
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(480.0f, 700.0f), ImGuiCond_Always);
        ImGui::Begin("##W2SlotStyleSurfaceProbe");
        ImDrawList *dl = ImGui::GetWindowDrawList();

        auto countVtx = [&](auto &&fn) {
          const int b = dl->VtxBuffer.Size;
          fn();
          return dl->VtxBuffer.Size - b;
        };

        c.rotate = countVtx([&]() {
          (void)renderItemPropertySections(
              chair, chair_edit, chair_caps, PropertyCommitMode::Buffered,
              {.map = &map, .client_data = &fx.cd, .show_header = false,
               .compact_layout = true, .id_scope = "W2Rot"});
        });
        c.direction = countVtx([&]() {
          (void)renderCreaturePropertySection(
              cr, cr_edit, PropertyCommitMode::Buffered,
              {.client_data = &fx.cd, .show_header = false,
               .compact_layout = true, .id_scope = "W2Dir"});
        });
        c.prop_hdr = countVtx([&]() {
          renderItemPropertyHeader(chair, {.client_data = &fx.cd});
          renderCreaturePropertyHeader(cr, {.client_data = &fx.cd});
        });
        c.spawn_hdr = countVtx([&]() {
          (void)renderSpawnPropertySection(
              sp, sp_edit, PropertyCommitMode::Buffered,
              {.map = &map, .show_header = true, .compact_layout = false,
               .id_scope = "W2SpHdr"});
        });
        c.cont_grid = countVtx([&]() {
          (void)renderContainerGrid(
              *bp_ptr, {.client_data = &fx.cd},
              {.panel_index = 0u, .active_slot_index = size_t{0u},
               .use_large_icons = true, .id_scope = "W2CGrid"});
        });
        c.compact_cont = countVtx([&]() {
          ItemSectionResult tmp{};
          renderCompactContainerSummary(
              *bp_ptr, bp_caps,
              {.map = &map, .client_data = &fx.cd, .compact_layout = true},
              82.0f, tmp);
        });
        c.spawn_roster = countVtx([&]() {
          (void)renderSpawnCreaturesPanel(
              sp_edit, batch_t, PropertyCommitMode::Buffered,
              {.map = &map, .client_data = &fx.cd, .compact_layout = true,
               .id_scope = "W2Roster"});
        });
        c.row_chrome_sel = countVtx([&]() {
          TileStackVisuals::drawRowChrome(
              dl, ImVec2(40.0f, 40.0f), ImVec2(260.0f, 78.0f),
              {.is_selected = true, .is_hovered = false, .is_border = false});
        });
        c.row_chrome_border_sel = countVtx([&]() {
          TileStackVisuals::drawRowChrome(
              dl, ImVec2(40.0f, 82.0f), ImVec2(260.0f, 120.0f),
              {.is_selected = true, .is_hovered = false, .is_border = true});
        });
        c.row_well = countVtx([&]() {
          TileStackVisuals::drawRowWellChrome(dl, ImVec2(40.0f, 130.0f),
                                              ImVec2(72.0f, 162.0f));
        });
        c.full_stack = countVtx([&]() {
          (void)stack_view.render(
              {.map = &map,
               .tile = tile,
               .tile_pos = house_pos,
               .client_data = &fx.cd,
               .brushes = &reg,
               .selected_target = {PropertyTargetKind::Item, house_pos,
                                   tile->getItem(0)->getInstanceId()}},
              {.show_toolbar = false,
               .selectable_entities = true,
               .always_show_entities_section = false,
               .external_selection = true,
               .list_child_id = "##W2StackList"},
              260.0f);
        });

        ImGui::End();
      });
      return c;
    };

    const auto r_cnt = measureStyleVtx(SlotStyle::Rounded);
    const auto s_cnt = measureStyleVtx(SlotStyle::Sunken);
    require(r_cnt.rotate != s_cnt.rotate,
            "Wave2: Rotate picker must render distinct chrome in Rounded vs Sunken");
    require(r_cnt.direction != s_cnt.direction,
            "Wave2: Creature Direction picker must render distinct chrome in Rounded vs Sunken");
    require(r_cnt.prop_hdr != s_cnt.prop_hdr,
            "Wave2: PropertyHeaderWidget must render distinct chrome in Rounded vs Sunken");
    require(r_cnt.spawn_hdr != s_cnt.spawn_hdr,
            "Wave2: Spawn header 36px well must render distinct chrome in Rounded vs Sunken");
    require(r_cnt.cont_grid != s_cnt.cont_grid,
            "Wave2: ContainerGridWidget slots must render distinct chrome in Rounded vs Sunken");
    require(r_cnt.compact_cont != s_cnt.compact_cont,
            "Wave2: Compact Container thumbs & [+] must render distinct chrome in Rounded vs Sunken");
    require(r_cnt.row_chrome_sel != s_cnt.row_chrome_sel,
            "Wave2: Items list row chrome must render distinct geometry in Rounded vs Sunken");
    require(r_cnt.row_chrome_border_sel > r_cnt.row_chrome_sel &&
                s_cnt.row_chrome_border_sel > s_cnt.row_chrome_sel,
            "Wave2: Selected border row must keep persistent left warning accent bar in BOTH Rounded and Sunken");
    require(r_cnt.row_well != s_cnt.row_well,
            "Wave2: Items/Entity 32x32 well chrome must render distinct geometry in Rounded vs Sunken");
    require(r_cnt.spawn_roster > 0 && s_cnt.spawn_roster > 0 &&
                r_cnt.full_stack > 0 && s_cnt.full_stack > 0,
            "Wave2: SpawnCreaturesPanel & full TileStackView (Items+Entities+Markers) must render in both styles");
  }

  // 2. Creature Direction inline row alignment with Respawn (s) + separator + ultra-narrow wrap start_x
  {
    ApplyDocumentLightTheme();
    const Creature &cr = *tile->getCreature();
    CreaturePropertyEdit edit = PropertyPlanner::readCreatureProperties(cr);
    edit.direction = 0;

    ImVec2 win_origin{};
    float label_w = 0.0f;
    float sep_y = -1.0f;
    size_t sep_count = 0u;
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      // Ultra-narrow width (205px): after padding (16) & label_w (~85), avail ~104px < 140px -> 2x2 wrap!
      ImGui::SetNextWindowSize(ImVec2(205.0f, 240.0f), ImGuiCond_Always);
      ImGui::Begin("##W2DirNarrowWrap");
      win_origin = ImGui::GetCursorScreenPos();
      label_w = std::max(
          82.0f, std::ceil(std::max(ImGui::CalcTextSize("Respawn (s)").x,
                                    ImGui::CalcTextSize("Direction").x) +
                           ImGui::GetStyle().ItemSpacing.x));
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const int v0 = dl->VtxBuffer.Size;
      (void)renderCreaturePropertySection(
          cr, edit, PropertyCommitMode::CommitOnDeactivate,
          {.client_data = &fx.cd, .show_header = false,
           .compact_layout = true, .id_scope = "W2DirNarrow"});
      const auto st =
          detail::inspectDrawRange(*dl, v0, ImGui::GetColorU32(ImGuiCol_Separator));
      sep_count = st.separator_ys.size();
      if (!st.separator_ys.empty()) {
        sep_y = st.separator_ys.front();
      }
      ImGui::End();
    });
    const float fh_sp = ImGui::GetFrameHeightWithSpacing();
    const float sp_y = ImGui::GetStyle().ItemSpacing.y;
    require(sep_count == 1u && sep_y >= win_origin.y + ImGui::GetFrameHeight() &&
                sep_y <= win_origin.y + fh_sp + 4.0f,
            "Wave2: Creature section must emit exactly 1 separator between Respawn (s) and Direction");

    // In 2x2 wrap mode, row 2 (South=2, West=3) must stay aligned at win_origin.x + label_w!
    const float row2_y =
        win_origin.y + fh_sp + (1.0f + sp_y) + 32.0f + sp_y + 16.0f;
    const float col0_x = win_origin.x + label_w + 16.0f;
    const float col1_x = win_origin.x + label_w + 32.0f + 4.0f + 16.0f;
    ImGuiIO &io = ImGui::GetIO();
    auto clickNarrow = [&](float x, float y) {
      auto frame = [&]() {
        runImGuiFrame([&]() {
          ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
          ImGui::SetNextWindowSize(ImVec2(205.0f, 240.0f), ImGuiCond_Always);
          ImGui::Begin("##W2DirNarrowWrap");
          (void)renderCreaturePropertySection(
              cr, edit, PropertyCommitMode::CommitOnDeactivate,
              {.client_data = &fx.cd, .show_header = false,
               .compact_layout = true, .id_scope = "W2DirNarrow"});
          ImGui::End();
        });
      };
      io.AddMousePosEvent(x, y);
      frame();
      io.AddMouseButtonEvent(0, true);
      frame();
      io.AddMouseButtonEvent(0, false);
      frame();
    };
    clickNarrow(col0_x, row2_y);
    require(edit.direction == 2,
            "Wave2: ultra-narrow 2x2 wrap must align South tile (row 2 col 0) under start_x (label_w)");
    clickNarrow(col1_x, row2_y);
    require(edit.direction == 3,
            "Wave2: ultra-narrow 2x2 wrap must align West tile (row 2 col 1) cleanly beside South");
  }

  // 3. Universal AID + UID horizontal Separator contract (zero missing, zero dangling, zero double!)
  {
    ApplyDocumentDarkTheme();
    auto countItemSeparators = [&](const Item &it, const ChunkedMap &m,
                                   bool compact, const char *tag) {
      const auto caps = PropertyCapabilityResolver::resolveItemCapabilities(
          it, tile, &fx.cd.getItemDefinitionStore(), m.getVersion(), &reg);
      ItemPropertyEdit ed = PropertyPlanner::readItemProperties(it);
      std::vector<float> ys;
      runImGuiFrame([&]() {
        ImGui::SetNextWindowPos(ImVec2(30.0f, 30.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(360.0f, 520.0f), ImGuiCond_Always);
        ImGui::Begin("##W2SepCheck");
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const int v0 = dl->VtxBuffer.Size;
        (void)renderItemPropertySections(
            it, ed, caps, PropertyCommitMode::Buffered,
            {.map = &m, .client_data = &fx.cd, .show_header = false,
             .compact_layout = compact, .id_scope = tag});
        ys = detail::inspectDrawRange(*dl, v0,
                                      ImGui::GetColorU32(ImGuiCol_Separator))
                 .separator_ys;
        ImGui::End();
      });
      // Guarantee ZERO double separators (consecutive separators must be separated by at least 1 row)
      const float min_gap = ImGui::GetFrameHeight();
      for (size_t i = 1u; i < ys.size(); ++i) {
        require((ys[i] - ys[i - 1u]) >= min_gap,
                std::string("Wave2: double separator detected for ") + tag);
      }
      return ys.size();
    };

    ChunkedMap map_v5;
    map_v5.createNew(32, 32, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);

    auto plain = fx.makeItem(2376);
    auto archway = fx.makeItem(1220);
    auto real_door = fx.makeItem(1209);
    auto backpack = fx.makeItem(1988);
    auto coin = fx.makeItem(2148, 10);
    auto vial = fx.makeItem(2006);
    auto amulet = fx.makeItem(2197);
    auto chair = fx.makeItem(1650);
    auto soul = fx.makeItem(34082);
    auto tp = fx.makeItem(1387);
    auto depot_only = fx.makeItem(2590);
    auto depot_cont = fx.makeItem(2589);
    auto book = fx.makeItem(1950);
    auto podium = fx.makeItem(35973);
    auto chg_tier = fx.makeItem(34085);

    // Zero dangling separators
    require(countItemSeparators(*plain, map, true, "PlainCmp") == 0u &&
                countItemSeparators(*plain, map, false, "PlainFull") == 0u,
            "Wave2: plain item must emit 0 separators below AID/UID");
    require(countItemSeparators(*archway, map, true, "ArchCmp") == 0u &&
                countItemSeparators(*archway, map, false, "ArchFull") == 0u,
            "Wave2: non-real door (Archway) must emit 0 separators below AID/UID");
    require(countItemSeparators(*backpack, map, false, "BpModal") == 0u,
            "Wave2: modal container left column must emit 0 separators below AID/UID");
    require(countItemSeparators(*soul, map_v5, true, "SoulV5") == 0u &&
                countItemSeparators(*podium, map_v5, true, "PodV5") == 0u,
            "Wave2: OTBM v5 hidden Tier/Podium items must emit 0 separators");

    // Exactly 1 separator below AID/UID for every single-capability item
    require(countItemSeparators(*backpack, map, true, "BpCmp") == 1u,
            "Wave2: compact container must emit 1 separator below AID/UID");
    require(countItemSeparators(*coin, map, true, "CoinCmp") == 1u &&
                countItemSeparators(*coin, map, false, "CoinFull") == 1u,
            "Wave2: stackable Count item must emit 1 separator below AID/UID");
    require(countItemSeparators(*vial, map, true, "VialCmp") == 1u &&
                countItemSeparators(*vial, map, false, "VialFull") == 1u,
            "Wave2: Fluid item must emit 1 separator below AID/UID");
    require(countItemSeparators(*amulet, map, true, "AmulCmp") == 1u &&
                countItemSeparators(*amulet, map, false, "AmulFull") == 1u,
            "Wave2: Charges item must emit 1 separator below AID/UID");
    require(countItemSeparators(*chair, map, true, "ChairCmp") == 1u &&
                countItemSeparators(*chair, map, false, "ChairFull") == 1u,
            "Wave2: Rotatable item must emit 1 separator below AID/UID");
    require(countItemSeparators(*soul, map, true, "SoulCmp") == 1u &&
                countItemSeparators(*soul, map, false, "SoulFull") == 1u,
            "Wave2: OTBM v4 Tier item must emit 1 separator below AID/UID");
    require(countItemSeparators(*real_door, map, true, "DoorCmp") == 1u &&
                countItemSeparators(*real_door, map, false, "DoorFull") == 1u,
            "Wave2: real Door must emit 1 separator below AID/UID");
    require(countItemSeparators(*tp, map, true, "TpCmp") == 1u &&
                countItemSeparators(*tp, map, false, "TpFull") == 1u,
            "Wave2: Teleport must emit 1 separator below AID/UID");
    require(countItemSeparators(*depot_only, map, true, "DepCmp") == 1u &&
                countItemSeparators(*depot_only, map, false, "DepFull") == 1u,
            "Wave2: Depot must emit 1 separator below AID/UID");
    require(countItemSeparators(*book, map, true, "BookCmp") == 1u &&
                countItemSeparators(*book, map, false, "BookFull") == 1u,
            "Wave2: Writable item must emit 1 separator below AID/UID");
    require(countItemSeparators(*podium, map, true, "PodCmp") == 1u &&
                countItemSeparators(*podium, map, false, "PodFull") == 1u,
            "Wave2: OTBM v4 Podium must emit 1 separator below AID/UID");

    // Multi-capability items: exact 1 separator per section, zero doubles
    require(countItemSeparators(*depot_cont, map, true, "DepContCmp") == 2u &&
                countItemSeparators(*depot_cont, map, false, "DepContFull") == 1u,
            "Wave2: Depot+Container must emit 2 separators in compact and 1 in modal (zero doubles)");
    require(countItemSeparators(*chg_tier, map, true, "ChgTierCmp") == 2u &&
                countItemSeparators(*chg_tier, map, false, "ChgTierFull") == 2u,
            "Wave2: Charges+Tier must emit 2 spaced separators (zero doubles)");
  }

  // 4. Standardized "Properties" header button label across EVERY entity type in Tile Properties
  {
    Services::AppSettings app_settings;
    Services::ViewSettings view_settings;
    BrowseTileWindow bt;
    bool vis = true;
    auto checkCta = [&](const char *what) {
      runImGuiFrame([&]() {
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(620.0f, 480.0f), ImGuiCond_Always);
        (void)bt.render({.session_id = 1u,
                         .map = &map,
                         .selection = &doc.getSelectionService(),
                         .client_data = &fx.cd,
                         .brushes = &reg,
                         .app_settings = &app_settings,
                         .view_settings = &view_settings,
                         .map_mutation_epoch = doc.getMapMutationEpoch(),
                         .has_session = true},
                        &vis);
      });
      require(std::string_view(bt.resolveInspectorCtaLabel()) == "Properties",
              std::string("Wave2: Tile Properties header CTA must be 'Properties' for ") +
                  what);
    };

    // Empty / no selection
    doc.getSelectionService().clear();
    checkCta("no selection");

    // Populate a tile with every major entity kind
    const Position all_pos{20, 20, 7};
    Tile *all_tile = map.getOrCreateTile(all_pos);
    all_tile->setGround(fx.makeItem(100));
    all_tile->addItem(fx.makeItem(2376)); // 0: Plain
    all_tile->addItem(fx.makeItem(1650)); // 1: Rotatable
    all_tile->addItem(fx.makeItem(1387)); // 2: Teleport
    all_tile->addItem(fx.makeItem(1988)); // 3: Container
    all_tile->addItem(fx.makeItem(35973));// 4: Podium
    all_tile->addItem(fx.makeItem(1950)); // 5: Writable
    all_tile->addItem(fx.makeItem(2589)); // 6: Depot
    all_tile->setCreature(std::make_unique<Creature>("Amber", 60, 2, true));
    all_tile->setSpawn(std::make_unique<Spawn>(all_pos, 3));

    doc.getSelectionService().selectGround(&map, all_pos);
    checkCta("Ground");
    constexpr std::array<const char *, 7> kItemNames{
        "Plain", "Rotatable", "Teleport", "Container",
        "Podium", "Writable", "Depot"};
    for (size_t i = 0u; i < kItemNames.size(); ++i) {
      doc.getSelectionService().clear();
      doc.getSelectionService().selectItem(&map, all_pos,
                                           static_cast<uint32_t>(i));
      checkCta(kItemNames[i]);
    }
    doc.getSelectionService().clear();
    doc.getSelectionService().selectCreature(&map, all_pos);
    checkCta("Creature");
    doc.getSelectionService().clear();
    doc.getSelectionService().selectSpawn(&map, all_pos);
    checkCta("Spawn");
  }

  // 5. Polish review regressions: empty nested container accent border & narrow Writable header wrap
  {
    ApplyDocumentLightTheme();
    auto bp_empty_bag = fx.makeItem(1988);
    auto empty_bag = fx.makeItem(1987); // Empty nested container!
    bp_empty_bag->addContainerItem(std::move(empty_bag));
    const auto bp_caps = PropertyCapabilityResolver::resolveItemCapabilities(
        *bp_empty_bag, tile, &fx.cd.getItemDefinitionStore(), map.getVersion(), &reg);
    const ImU32 info_u32 = ImGui::ColorConvertFloat4ToU32(SemanticColors::INFO);
    bool saw_info_accent = false;
    runImGuiFrame([&]() {
      ScopedSlotStyle guard(SlotStyle::Rounded);
      ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(360.0f, 200.0f), ImGuiCond_Always);
      ImGui::Begin("##W2EmptyNestedCont");
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const int v0 = dl->VtxBuffer.Size;
      ItemSectionResult tmp{};
      renderCompactContainerSummary(
          *bp_empty_bag, bp_caps,
          {.map = &map, .client_data = &fx.cd, .compact_layout = true}, 82.0f,
          tmp);
      for (int i = v0; i < dl->VtxBuffer.Size; ++i) {
        if (dl->VtxBuffer[i].col == info_u32) {
          saw_info_accent = true;
          break;
        }
      }
      ImGui::End();
    });
    require(saw_info_accent,
            "Wave2 polish: empty nested container thumbnail must receive SC::INFO accent border");

    // Narrow Writable header must wrap status onto line 2 instead of clipping char counter
    std::string txt_body = "Hello";
    auto measureWritableH = [&](float width, const char *scope) {
      float h = 0.0f;
      runImGuiFrame([&]() {
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(width, 320.0f), ImGuiCond_Always);
        ImGui::Begin(scope);
        const float y0 = ImGui::GetCursorPosY();
        (void)inputWritableText(
            txt_body, {.max_text_len = 512,
                       .can_read_text = true,
                       .can_write_text = true,
                       .default_height = 160.0f,
                       .fill_available_height = false,
                       .id_scope = scope});
        h = ImGui::GetCursorPosY() - y0;
        ImGui::End();
      });
      return h;
    };
    const float wide_w_h = measureWritableH(420.0f, "##W2WritWide");
    const float narrow_w_h = measureWritableH(220.0f, "##W2WritNarrow");
    require(narrow_w_h >= wide_w_h + ImGui::GetTextLineHeight() * 0.75f,
            "Wave2 polish: narrow Writable header must wrap status indicator to line 2 to avoid clipping char counter");
  }

  std::cout
      << "[PASS] SlotStyle Wave 2 (Properties/Items Rounded vs Sunken, Inline Direction + Wrap, Universal AID/UID Separator, Standardized Properties CTA)\n";
}

} // namespace PropertiesSlotStyleWave2Tests
