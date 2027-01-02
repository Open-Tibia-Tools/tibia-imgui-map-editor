#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/SlotStyle.h"
#include "Core/ThemeType.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTypes.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Widgets/Properties/CompactItemSummarySections.h"
#include "UI/Widgets/Properties/ContainerGridWidget.h"
#include "UI/Widgets/Properties/CreatureSpawnSections.h"
#include "UI/Widgets/Properties/ItemPropertySections.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "UI/Widgets/Properties/SpawnCreaturesPanel.h"
#include "UI/Widgets/Properties/TileEntitiesSection.h"
#include "UI/Widgets/Properties/TileStackView.h"
#include "UI/Widgets/Properties/TileStackVisuals.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <array>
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

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Core;
using namespace MapEditor::Domain;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::UI;
using namespace MapEditor::UI::Properties;
using PropertiesUiTestSupport::clickScreenPos;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

void addWidgetCatalogItems(PropertiesTestFixture &fx) {
  auto add = [&](uint16_t sid, const char *name, auto &&cfg) {
    ItemType t{};
    t.server_id = sid;
    t.client_id = sid;
    t.name = name;
    cfg(t);
    fx.addItemTypeIfMissing(std::move(t));
  };
  add(1220, "stone archway",
      [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
  add(1950, "book", [](ItemType &t) {
    t.flags =
        ItemFlag::CanReadText | ItemFlag::CanWriteText | ItemFlag::Pickupable;
    t.maxTextLen = 512;
  });
  add(2006, "vial", [](ItemType &t) { t.group = ItemGroup::Fluid; });
  add(2197, "stone skin amulet", [](ItemType &t) { t.charges = 5; });
  add(2589, "depot chest", [](ItemType &t) {
    t.item_type = ItemTypeEnum::Depot;
    t.volume = 30;
  });
  add(2590, "depot locker", [](ItemType &t) {
    t.item_type = ItemTypeEnum::Depot;
    t.volume = 0;
  });
  add(4542, "grass border", [](ItemType &t) {
    t.flags = ItemFlag::AlwaysOnBottom;
    t.always_on_top_order = 1;
  });
  add(34082, "soulcutter", [](ItemType &t) {
    t.weapon_type = WeaponType::Sword;
    t.classification = 4;
  });
  add(34085, "charged blade", [](ItemType &t) {
    t.weapon_type = WeaponType::Sword;
    t.classification = 4;
    t.charges = 10;
  });
  add(35973, "podium of renown",
      [](ItemType &t) { t.item_type = ItemTypeEnum::Podium; });
}

void testItemCreatureSpawnWidgetsAndSectionLayout() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  PropertiesTestFixture fx;
  addWidgetCatalogItems(fx);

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

  ChunkedMap map_v4, map_v5;
  map_v4.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  map_v4.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Tfs,
      .otbm_version = OtbmVersion::V4,
      .fluid_mapping = FluidMapping::Tfs});
  map_v5.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  map_v5.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V5,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .fluid_mapping = FluidMapping::Canary});
  Tile *tile = map_v4.getOrCreateTile({10, 10, 7});
  tile->setHouseId(1u);
  tile->setGround(fx.makeItem(100));

  // 1. Hover-only tooltip guard: keyboard-focused input with mouse away must NOT report hover
  bool hovered_on_focus = true;
  ImGui::GetIO().AddMousePosEvent(0.0f, 0.0f);
  runImGuiFrame([&]() {
    ImGui::SetNextWindowPos(ImVec2(200.0f, 200.0f));
    ImGui::Begin("##TooltipHoverTest");
    int32_t v = 0;
    (void)inputIntRange("##FocusedAid", v, 0, 65535, PropertyCommitMode::Buffered,
                        {.tooltip = "Script identifier", .request_focus = true});
    hovered_on_focus =
        isLastItemHoveredByMouse(ImGuiHoveredFlags_AllowWhenDisabled);
    ImGui::End();
  });
  require(!hovered_on_focus,
          "keyboard-focused input must never trigger hover-only tooltip when mouse is away");

  // 2. Deterministic section layout heights (zero dangling separators, zero OTBM v5 leakage,
  //    single-row stackable Count without 1..100 presets, >=160/220px Writable + narrow wrap)
  float sep_h = 0.0f;
  float fh_sp = 0.0f;
  float sp_y = 0.0f;
  runImGuiFrame([&]() {
    ImGui::Begin("##SepMeasure");
    Typography::ScopedFont body_font(Typography::Role::Body);
    const float y0 = ImGui::GetCursorPosY();
    ImGui::Separator();
    sep_h = ImGui::GetCursorPosY() - y0;
    fh_sp = ImGui::GetFrameHeightWithSpacing();
    sp_y = ImGui::GetStyle().ItemSpacing.y;
    ImGui::End();
  });

  auto measureItemH = [&](const Item &it, const ChunkedMap &m, bool compact,
                          const char *tag,
                          ImVec2 win_sz = ImVec2(360.0f, 520.0f)) {
    const auto caps = PropertyCapabilityResolver::resolveItemCapabilities(
        it, tile, &fx.cd.getItemDefinitionStore(), m, &reg);
    ItemPropertyEdit ed = PropertyPlanner::readItemProperties(it);
    float h = 0.0f;
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(30.0f, 30.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(win_sz, ImGuiCond_Always);
      ImGui::Begin(tag);
      const float y0 = ImGui::GetCursorPosY();
      (void)renderItemPropertySections(
          it, ed, caps, PropertyCommitMode::Buffered,
          {.map = &m, .client_data = &fx.cd, .show_header = false,
           .compact_layout = compact, .id_scope = tag});
      h = ImGui::GetCursorPosY() - y0;
      ImGui::End();
    });
    return h;
  };

  auto plain = fx.makeItem(2376), archway = fx.makeItem(1220),
       real_door = fx.makeItem(1209), backpack = fx.makeItem(1988),
       coin = fx.makeItem(2148, 10), vial = fx.makeItem(2006),
       amulet = fx.makeItem(2197), chair = fx.makeItem(1650),
       soul = fx.makeItem(34082), tp = fx.makeItem(1387),
       depot_only = fx.makeItem(2590), depot_cont = fx.makeItem(2589),
       book = fx.makeItem(1950), podium = fx.makeItem(35973),
       chg_tier = fx.makeItem(34085);

  const float plain_cmp = measureItemH(*plain, map_v4, true, "##HPlainCmp");
  const float plain_full = measureItemH(*plain, map_v4, false, "##HPlainFull");

  require(std::abs(measureItemH(*archway, map_v4, true, "##HArchCmp") - plain_cmp) < 0.5f &&
              std::abs(measureItemH(*archway, map_v4, false, "##HArchFull") - plain_full) < 0.5f &&
              std::abs(measureItemH(*backpack, map_v4, false, "##HBpModal") - plain_full) < 0.5f &&
              std::abs(measureItemH(*soul, map_v5, true, "##HSoulV5") - plain_cmp) < 0.5f,
          "Archway, modal backpack, and OTBM v5 hidden Tier must render identically to plain item");
  require(measureItemH(*podium, map_v5, true, "##HPodV5") > plain_cmp + sep_h &&
              measureItemH(*podium, map_v5, false, "##HPodV5Full") > plain_full + sep_h,
          "P0-05: unsupported podium must render podium_omitted_reason banner cleanly");

  const float expected_one_row = sep_h + fh_sp;
  for (const auto &[item_ptr, name] :
       std::array<std::pair<const Item *, const char *>, 5>{
           {{coin.get(), "Count"},
            {vial.get(), "Fluid"},
            {amulet.get(), "Charges"},
            {real_door.get(), "Door"},
            {depot_only.get(), "Depot"}}}) {
    const float cmp_d =
        measureItemH(*item_ptr, map_v4, true, "##HOneCmp") - plain_cmp;
    const float full_d =
        measureItemH(*item_ptr, map_v4, false, "##HOneFull") - plain_full;
    require(std::abs(cmp_d - expected_one_row) < 2.0f &&
                std::abs(full_d - expected_one_row) < 2.0f,
            std::string("single-row capability must emit exactly 1 separator + 1 row for ") +
                name + " (cmp_d=" + std::to_string(cmp_d) +
                ", full_d=" + std::to_string(full_d) +
                ", expected=" + std::to_string(expected_one_row) +
                ", sep_h=" + std::to_string(sep_h) +
                ", fh_sp=" + std::to_string(fh_sp) + ")");
  }

  const float depot_cont_cmp_d =
      measureItemH(*depot_cont, map_v4, true, "##HDepContCmp") - plain_cmp;
  const float depot_cont_full_d =
      measureItemH(*depot_cont, map_v4, false, "##HDepContFull") - plain_full;
  require(std::abs(depot_cont_cmp_d - expected_one_row) < 2.0f &&
              std::abs(depot_cont_full_d - expected_one_row) < 2.0f,
          "Depot with XML volume must exclude Container section (RME parity)");
  require(measureItemH(*backpack, map_v4, true, "##HBpCmp") >
              plain_cmp + sep_h + 24.0f,
          "Container compact layout adds Contents row + separator");
  require(measureItemH(*chg_tier, map_v4, true, "##HChgTierCmp") >
              measureItemH(*soul, map_v4, true, "##HSoulCmp") + sep_h + fh_sp - 2.0f,
          "Charges+Tier renders both separated sections cleanly");
  require(measureItemH(*tp, map_v4, true, "##HTpCmp") <= fh_sp * 4.5f + 8.0f,
          "compact Teleport omits Game/Minimap preview");
  require(measureItemH(*chair, map_v4, true, "##HChairCmp") > plain_cmp + sep_h + 28.0f,
          "Rotatable chair emits Rotate-to picker below separator");

  // Writable >=160/220px & narrow wrap
  const float cmp_short =
      measureItemH(*book, map_v4, true, "##HTxtShort", ImVec2(320.0f, 220.0f));
  const float cmp_tall =
      measureItemH(*book, map_v4, true, "##HTxtTall", ImVec2(320.0f, 520.0f));
  const float modal_txt =
      measureItemH(*book, map_v4, false, "##HTxtModal", ImVec2(500.0f, 440.0f));
  require(cmp_short >= 160.0f + fh_sp * 2.0f && cmp_tall > cmp_short + 150.0f &&
              modal_txt >= 220.0f + fh_sp * 2.0f,
          "Writable text box enforces >=160/220px min height and expands to fill");

  std::string txt_body = "Hello";
  auto measureWritableH = [&](float width, const char *scope) {
    float h = 0.0f;
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(width, 320.0f), ImGuiCond_Always);
      ImGui::Begin(scope);
      const float y0 = ImGui::GetCursorPosY();
      (void)inputWritableText(txt_body,
                              {.max_text_len = 512, .can_read_text = true,
                               .can_write_text = true, .default_height = 160.0f,
                               .fill_available_height = false,
                               .id_scope = scope});
      h = ImGui::GetCursorPosY() - y0;
      ImGui::End();
    });
    return h;
  };
  require(measureWritableH(220.0f, "##WritNarrow") >=
              measureWritableH(420.0f, "##WritWide") +
                  ImGui::GetTextLineHeight() * 0.75f,
          "narrow Writable header wraps status onto line 2");

  // 3. Creature Direction inline tiles (0..3 click) & ultra-narrow 2x2 wrap
  Creature dragon("Dragon", 60, 2, false);
  CreaturePropertyEdit cr_cmp = PropertyPlanner::readCreatureProperties(dragon);
  CreaturePropertyEdit cr_full = PropertyPlanner::readCreatureProperties(dragon);
  float compact_h = 0.0f, full_h = 0.0f;
  ImVec2 tile_origin{};
  runImGuiFrame([&]() {
    ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(320.0f, 400.0f), ImGuiCond_Always);
    ImGui::Begin("##CreatureUnit");
    const float y0 = ImGui::GetCursorPosY();
    (void)renderCreaturePropertySection(
        dragon, cr_cmp, PropertyCommitMode::CommitOnDeactivate,
        {.client_data = &fx.cd, .show_header = false, .compact_layout = true,
         .id_scope = "CrCmp"});
    compact_h = ImGui::GetCursorPosY() - y0;
    const float y1 = ImGui::GetCursorPosY();
    tile_origin = ImGui::GetCursorScreenPos();
    (void)renderCreaturePropertySection(
        dragon, cr_full, PropertyCommitMode::Buffered,
        {.client_data = &fx.cd, .show_header = false, .compact_layout = false,
         .id_scope = "CrFull"});
    full_h = ImGui::GetCursorPosY() - y1;
    ImGui::End();
  });
  require(compact_h <= fh_sp + sep_h + 32.0f + sp_y * 2.0f &&
              full_h <= fh_sp + sep_h + 40.0f + sp_y * 2.0f,
          "Creature section omits '(1 min 0 sec)' and renders inline 32/40px Direction tiles");

  const float full_lbl_w = std::max(
      98.0f, std::ceil(std::max(ImGui::CalcTextSize("Spawn Time (s)").x,
                                ImGui::CalcTextSize("Direction").x) +
                       ImGui::GetStyle().ItemSpacing.x));
  auto stepCrFull = [&]() {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(320.0f, 400.0f), ImGuiCond_Always);
      ImGui::Begin("##CreatureUnit");
      (void)renderCreaturePropertySection(
          dragon, cr_cmp, PropertyCommitMode::CommitOnDeactivate,
          {.client_data = &fx.cd, .show_header = false, .compact_layout = true,
           .id_scope = "CrCmp"});
      (void)renderCreaturePropertySection(
          dragon, cr_full, PropertyCommitMode::Buffered,
          {.client_data = &fx.cd, .show_header = false, .compact_layout = false,
           .id_scope = "CrFull"});
      ImGui::End();
    });
  };
  for (int d = 0; d < 4; ++d) {
    clickScreenPos(stepCrFull,
                   tile_origin.x + full_lbl_w + static_cast<float>(d) * 44.0f +
                       20.0f,
                   tile_origin.y + fh_sp + sep_h + 20.0f);
    require(cr_full.direction == d,
            "clicking inline Direction tile selects direction " +
                std::to_string(d));
  }

  CreaturePropertyEdit cr_narrow = PropertyPlanner::readCreatureProperties(dragon);
  cr_narrow.direction = 0;
  ImVec2 narrow_origin{};
  float narrow_lbl_w = 0.0f, narrow_h = 0.0f;
  auto stepCrNarrow = [&]() {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(205.0f, 240.0f), ImGuiCond_Always);
      ImGui::Begin("##DirNarrowWrap");
      narrow_origin = ImGui::GetCursorScreenPos();
      const float y0 = ImGui::GetCursorPosY();
      narrow_lbl_w = std::max(
          82.0f, std::ceil(std::max(ImGui::CalcTextSize("Respawn (s)").x,
                                    ImGui::CalcTextSize("Direction").x) +
                           ImGui::GetStyle().ItemSpacing.x));
      (void)renderCreaturePropertySection(
          dragon, cr_narrow, PropertyCommitMode::CommitOnDeactivate,
          {.client_data = &fx.cd, .show_header = false, .compact_layout = true,
           .id_scope = "DirNarrow"});
      narrow_h = ImGui::GetCursorPosY() - y0;
      ImGui::End();
    });
  };
  stepCrNarrow();
  require(narrow_h >= fh_sp + sep_h + 64.0f,
          "ultra-narrow Creature Direction wraps to 2 rows below separator");
  const float row2_y =
      narrow_origin.y + fh_sp + sep_h + 32.0f + sp_y + 16.0f;
  clickScreenPos(stepCrNarrow, narrow_origin.x + narrow_lbl_w + 16.0f, row2_y);
  require(cr_narrow.direction == 2,
          "2x2 wrap aligns South (row 2 col 0) under start_x");
  clickScreenPos(stepCrNarrow, narrow_origin.x + narrow_lbl_w + 52.0f, row2_y);
  require(cr_narrow.direction == 3,
          "2x2 wrap aligns West (row 2 col 1) beside South");

  // 4. Spawn section & SpawnCreaturesPanel Trash/Restore contracts
  Spawn sp_plain(Position{10, 10, 7}, 4, SpawnKind::Monster, 0);
  Spawn sp_split(Position{12, 10, 7}, 5, SpawnKind::Monster | SpawnKind::Npc, 2);
  Spawn sp_npc(Position{14, 10, 7}, 3, SpawnKind::Npc, 3);
  SpawnPropertyEdit e_plain = PropertyPlanner::readSpawnProperties(sp_plain);
  SpawnPropertyEdit e_split = PropertyPlanner::readSpawnProperties(sp_split);
  SpawnPropertyEdit e_npc = PropertyPlanner::readSpawnProperties(sp_npc);
  require(!e_plain.separate_npc_radius && e_split.separate_npc_radius &&
              !e_npc.separate_npc_radius,
          "separate_npc_radius auto-enables only for distinct Monster+NPC radii");
  float sp_cmp_h = 0.0f, sp_split_h = 0.0f;
  runImGuiFrame([&]() {
    ImGui::SetNextWindowSize(ImVec2(260.0f, 400.0f), ImGuiCond_Always);
    ImGui::Begin("##SpawnUnit");
    const float y0 = ImGui::GetCursorPosY();
    (void)renderSpawnPropertySection(
        sp_plain, e_plain, PropertyCommitMode::CommitOnDeactivate,
        {.map = &map_v5, .show_npc_radius_override = false, .show_header = false,
         .compact_layout = true, .id_scope = "SpPlain"});
    sp_cmp_h = ImGui::GetCursorPosY() - y0;
    const float y1 = ImGui::GetCursorPosY();
    (void)renderSpawnPropertySection(
        sp_split, e_split, PropertyCommitMode::CommitOnDeactivate,
        {.map = &map_v5, .show_npc_radius_override = true, .show_header = false,
         .compact_layout = true, .id_scope = "SpSplit"});
    sp_split_h = ImGui::GetCursorPosY() - y1;
    (void)renderSpawnPropertySection(
        sp_npc, e_npc, PropertyCommitMode::Buffered,
        {.map = &map_v5, .id_scope = "SpNpc"});
    ImGui::End();
  });
  require(sp_cmp_h <= fh_sp + sp_y * 1.5f &&
              sp_split_h <= fh_sp * 3.0f + sp_y * 4.0f,
          "compact Spawn section omits Area captions and Contains row");

  const Position cpos{6, 6, 7};
  Tile *ctile = map_v4.getOrCreateTile(cpos);
  ctile->setGround(fx.makeItem(100));
  ctile->setCreature(std::make_unique<Creature>("Sam", 60, 2, true));
  const uint64_t sam_id = ctile->getCreature()->getInstanceId();

  for (const ThemeType theme :
       {ThemeType::DocumentLight, ThemeType::DocumentDark}) {
    ApplyTheme(theme);
    const ImU32 danger =
        ImGui::ColorConvertFloat4ToU32(SemanticColors::DangerText());
    const ImU32 primary =
        ImGui::ColorConvertFloat4ToU32(SemanticColors::TextPrimary());
    const ImU32 disabled_col = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    require(danger != primary && danger != disabled_col,
            "SemanticColors::DangerText() stays distinct from primary and disabled text");

    auto clickRosterRightBtn = [&](SpawnPropertyEdit &ed,
                                   PropertyCommitMode mode, const char *scope) {
      int32_t batch_t = 60;
      SpawnCreaturesPanelResult last{};
      auto stepRoster = [&]() {
        runImGuiFrame([&]() {
          ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
          ImGui::SetNextWindowSize(ImVec2(320.0f, 240.0f), ImGuiCond_Always);
          ImGui::Begin(scope);
          const auto r = renderSpawnCreaturesPanel(
              ed, batch_t, mode,
              {.map = &map_v4, .client_data = &fx.cd, .compact_layout = true,
               .id_scope = scope});
          if (r.delete_creature_target.has_value()) {
            last.delete_creature_target = r.delete_creature_target;
          }
          last.changed |= r.changed;
          ImGui::End();
        });
      };
      stepRoster();
      ImGuiWindow *sc = findWindowContaining("##SpawnCreaturesScroll");
      require(sc != nullptr, "##SpawnCreaturesScroll exists");
      clickScreenPos(stepRoster, sc->InnerRect.Max.x - 12.0f,
                     sc->DC.CursorStartPos.y + 18.0f);
      return last;
    };

    SpawnPropertyEdit live_on{};
    live_on.creature_edits.push_back(
        {.pos = cpos, .instance_id = sam_id, .name = "Sam", .is_npc = true,
         .spawn_time = 60, .original_spawn_time = 60});
    const auto r_on = clickRosterRightBtn(
        live_on, PropertyCommitMode::CommitOnDeactivate, "##SpLiveOn");
    require(r_on.delete_creature_target.has_value() &&
                r_on.delete_creature_target->instance_id == sam_id,
            "enabled live Spawn Trash button emits delete_creature_target");

    SpawnPropertyEdit live_off = live_on;
    live_off.creature_edits[0].instance_id = 0u;
    require(!clickRosterRightBtn(live_off, PropertyCommitMode::CommitOnDeactivate,
                                 "##SpLiveOff")
                 .delete_creature_target.has_value(),
            "disabled live Spawn Trash button (instance_id == 0) must not fire");

    SpawnPropertyEdit buf_ed = live_on;
    require(clickRosterRightBtn(buf_ed, PropertyCommitMode::Buffered, "##SpBuf")
                    .changed &&
                buf_ed.creature_edits[0].marked_for_delete,
            "buffered Spawn Trash marks creature for deletion");
    require(clickRosterRightBtn(buf_ed, PropertyCommitMode::Buffered, "##SpBuf")
                    .changed &&
                !buf_ed.creature_edits[0].marked_for_delete,
            "buffered Spawn Restore button unmarks creature");
  }
}

void testPropertiesAndContainerGridSlotStyleIntegration() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  addWidgetCatalogItems(fx);

  require(TileStackVisuals::kRowHeight == 38.0f &&
              TileEntitiesSection::kEntityRowH == 38.0f &&
              TileEntitiesSection::kMarkerRowH == 38.0f &&
              TileStackVisuals::kIconBoxSize == 32.0f &&
              TileEntitiesSection::kEntityIconSz == 32.0f &&
              TileEntitiesSection::kMarkerIconSz == 32.0f,
          "Item, Creature, Spawn, Waypoint & Town rows share 38px height & 32x32 wells");

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  const Position pos{10, 10, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(fx.makeItem(100));
  tile->addItem(fx.makeItem(4542));
  tile->addItem(fx.makeItem(1650));
  auto bp = fx.makeItem(1988);
  Item *bp_ptr = bp.get();
  tile->addItem(std::move(bp));
  tile->addContainerItem(*bp_ptr, fx.makeItem(1987)); // Empty nested bag
  tile->setCreature(std::make_unique<Creature>("Amber", 60, 2, true));
  tile->setSpawn(std::make_unique<Spawn>(pos, 3));
  map.addWaypoint("Center WP", pos);
  map.addTown(1u, "Thais", pos);

  require(ContainerEditSession::isItemContainer(
              *bp_ptr->getContainerItems()[0],
              &fx.cd.getItemDefinitionStore()),
          "empty nested bag satisfies isItemContainer() for accent border");

  for (const ThemeType theme :
       {ThemeType::DocumentLight, ThemeType::DocumentDark}) {
    ApplyTheme(theme);
    const ImU32 info_u32 = ImGui::ColorConvertFloat4ToU32(SemanticColors::INFO);
    auto measureSurfaceLayout = [&](SlotStyle style) {
      float total_h = 0.0f;
      const Item &chair = *tile->getItem(1);
      const auto chair_caps = PropertyCapabilityResolver::resolveItemCapabilities(
          chair, tile, &fx.cd.getItemDefinitionStore(), map);
      ItemPropertyEdit chair_edit = PropertyPlanner::readItemProperties(chair);
      const auto bp_caps = PropertyCapabilityResolver::resolveItemCapabilities(
          *bp_ptr, tile, &fx.cd.getItemDefinitionStore(), map);
      const Creature &cr = *tile->getCreature();
      CreaturePropertyEdit cr_edit = PropertyPlanner::readCreatureProperties(cr);
      const Spawn &sp = *tile->getSpawn();
      SpawnPropertyEdit sp_edit = PropertyPlanner::readSpawnProperties(sp);
      TileStackView stack_view;

      runImGuiFrame([&]() {
        ScopedSlotStyle guard(style);
        const SlotChromeColors colors = resolveSlotChromeColors();
        const ResolvedSlotChrome acc_vis = resolveSlotChromeVisuals(
            {.accent_border = info_u32, .accent_thickness = 1.5f}, colors);
        require(colors.style == style &&
                    activeSlotRounding(3.0f) ==
                        (style == SlotStyle::Rounded ? 3.0f : 0.0f) &&
                    acc_vis.draw_accent_frame && acc_vis.border_color == info_u32,
                "SlotChrome resolves style, rounding, and nested accent_border cleanly");

        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(480.0f, 700.0f), ImGuiCond_Always);
        ImGui::Begin("##PropSlotStyleProbe");
        const float y0 = ImGui::GetCursorPosY();
        (void)renderItemPropertySections(
            chair, chair_edit, chair_caps, PropertyCommitMode::Buffered,
            {.map = &map, .client_data = &fx.cd, .show_header = false,
             .compact_layout = true, .id_scope = "SSRot"});
        (void)renderCreaturePropertySection(
            cr, cr_edit, PropertyCommitMode::Buffered,
            {.client_data = &fx.cd, .show_header = false,
             .compact_layout = true, .id_scope = "SSDir"});
        renderItemPropertyHeader(chair, {.client_data = &fx.cd});
        renderCreaturePropertyHeader(cr, {.client_data = &fx.cd});
        (void)renderSpawnPropertySection(
            sp, sp_edit, PropertyCommitMode::Buffered,
            {.map = &map, .show_header = true, .compact_layout = false,
             .id_scope = "SSSpHdr"});
        (void)renderContainerGrid(
            *bp_ptr, {.client_data = &fx.cd},
            {.panel_index = 0u, .show_header = true, .is_container_active = true,
             .active_slot_index = size_t{0u}, .allow_copy_paste = false,
             .capacity_override = 4u, .id_scope = "SSCGridHdr"});
        (void)renderContainerGrid(
            *bp_ptr, {.client_data = &fx.cd},
            {.panel_index = 1u, .show_header = false, .allow_copy_paste = false,
             .capacity_override = 4u, .id_scope = "SSCGridNoHdr"});
        ItemSectionResult tmp{};
        renderCompactContainerSummary(
            *bp_ptr, bp_caps,
            {.map = &map, .client_data = &fx.cd, .compact_layout = true}, 82.0f,
            tmp);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        TileStackVisuals::drawRowChrome(
            dl, ImVec2(40.0f, 40.0f), ImVec2(260.0f, 78.0f),
            {.is_selected = true, .is_hovered = false, .is_border = false});
        TileStackVisuals::drawRowChrome(
            dl, ImVec2(40.0f, 82.0f), ImVec2(260.0f, 120.0f),
            {.is_selected = true, .is_hovered = false, .is_border = true});
        TileStackVisuals::drawRowWellChrome(dl, ImVec2(40.0f, 130.0f),
                                            ImVec2(72.0f, 162.0f));
        (void)stack_view.render(
            {.map = &map, .tile = tile, .tile_pos = pos, .client_data = &fx.cd,
             .selected_target = {PropertyTargetKind::Item, pos,
                                 tile->getItem(0)->getInstanceId()}},
            {.show_toolbar = false, .selectable_entities = true,
             .external_selection = true, .list_child_id = "##SSStackList"},
            200.0f);
        total_h = ImGui::GetCursorPosY() - y0;
        require(getActiveSlotStyle() == style,
                "Properties surfaces must never leak SlotStyle");
        ImGui::End();
      });
      return total_h;
    };

    const float r_h = measureSurfaceLayout(SlotStyle::Rounded);
    const float s_h = measureSurfaceLayout(SlotStyle::Sunken);
    require(r_h > 300.0f && std::abs(r_h - s_h) < 0.5f,
            "Properties, ContainerGrid & Items surfaces preserve identical layout across Rounded and Sunken");
  }

  // ContainerGridWidget interactive clicks (FocusContainer, OpenContainerSlot, AddAtSlot) in both styles
  ContainerGridAction last_act{};
  ImVec2 origin{};
  auto renderGrid = [&](SlotStyle style) {
    runImGuiFrame([&]() {
      ScopedSlotStyle guard(style);
      ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(320.0f, 360.0f), ImGuiCond_Always);
      ImGui::Begin("##CGridClickCheck");
      origin = ImGui::GetCursorScreenPos();
      last_act = renderContainerGrid(
          *bp_ptr, {.client_data = &fx.cd},
          {.panel_index = 0u, .show_header = true, .is_container_active = false,
           .use_large_icons = true, .allow_copy_paste = false,
           .capacity_override = 4u, .id_scope = "CGridClick"});
      ImGui::End();
    });
  };
  for (const SlotStyle style : {SlotStyle::Rounded, SlotStyle::Sunken}) {
    auto step = [&]() { renderGrid(style); };
    step();
    const float hdr_h = ImGui::GetFrameHeight() + 8.0f;
    clickScreenPos(step, origin.x + 40.0f, origin.y + hdr_h * 0.5f);
    require(last_act.kind == ContainerGridActionKind::FocusContainer,
            "clicking container header emits FocusContainer");
    clickScreenPos(step, origin.x + 24.0f, origin.y + hdr_h + 24.0f);
    require(last_act.kind == ContainerGridActionKind::OpenContainerSlot &&
                last_act.slot_index == 0u,
            "clicking nested bag slot emits OpenContainerSlot");
    clickScreenPos(step, origin.x + 65.0f, origin.y + hdr_h + 24.0f);
    require(last_act.kind == ContainerGridActionKind::AddAtSlot &&
                last_act.slot_index == 1u,
            "clicking empty slot emits AddAtSlot");
  }
}

} // namespace

TME_TEST_MAIN(PropertiesWidgetsUiTests) {
  try {
    testItemCreatureSpawnWidgetsAndSectionLayout();
    testPropertiesAndContainerGridSlotStyleIntegration();
    std::cout << "PropertiesWidgetsUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "PropertiesWidgetsUiTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
