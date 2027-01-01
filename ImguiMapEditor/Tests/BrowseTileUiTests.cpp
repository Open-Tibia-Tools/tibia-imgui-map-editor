#include "Core/ThemeType.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseTileController.h"
#include "Services/AppSettings.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/ViewSettings.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Windows/BrowseTile/BrowseTileFrameChrome.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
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
using namespace MapEditor::Core;
using namespace MapEditor::Domain;
using MapEditor::Domain::Selection::SelectionEntry;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::UI;
using PropertiesUiTestSupport::clickScreenPos;
using PropertiesUiTestSupport::findWindowByLeaf;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::isTooltipActiveThisFrame;
using PropertiesUiTestSupport::MockDocumentSession;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using PropertiesUiTestSupport::sendKey;
using PropertiesUiTestSupport::tapPopupButton;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

void addBrowseTileCatalogItems(PropertiesTestFixture &fx) {
  auto add = [&](uint16_t sid, const char *name, auto &&cfg) {
    ItemType t{};
    t.server_id = sid;
    t.client_id = sid;
    t.name = name;
    cfg(t);
    fx.addItemTypeIfMissing(std::move(t));
  };
  add(1950, "book", [](ItemType &t) {
    t.flags =
        ItemFlag::CanReadText | ItemFlag::CanWriteText | ItemFlag::Pickupable;
    t.maxTextLen = 512;
  });
  add(2589, "depot chest", [](ItemType &t) {
    t.item_type = ItemTypeEnum::Depot;
    t.volume = 30;
  });
  add(4444, "ceremonial ornate golden dragon trophy", [](ItemType &) {});
  add(35973, "podium of renown",
      [](ItemType &t) { t.item_type = ItemTypeEnum::Podium; });
  fx.cd.rebuildItemIndexes();
}

void testLifecycleDeferredSelectionAndCommitOnDeactivate() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos_a{4, 4, 7}, pos_b{6, 6, 7};
  Tile *tile_a = map.getOrCreateTile(pos_a);
  tile_a->setGround(fx.makeItem(100));
  tile_a->addItem(fx.makeItem(2376)); // Sword (bottom)
  tile_a->addItem(fx.makeItem(2597)); // Letter (top)
  const uint64_t sword_a_id = tile_a->getItem(0)->getInstanceId();
  const uint64_t letter_a_id = tile_a->getItem(1)->getInstanceId();

  Tile *tile_b = map.getOrCreateTile(pos_b);
  tile_b->setGround(fx.makeItem(100));
  auto coin_b = fx.makeItem(2148, 42);
  coin_b->setActionId(777);
  tile_b->addItem(std::move(coin_b));
  const uint64_t coin_b_id = tile_b->getItem(0)->getInstanceId();

  Services::AppSettings app_settings;
  Services::ViewSettings view_settings;
  PropertyUniquenessIndex uid_index;
  doc.setUniquenessIndex(&uid_index);

  BrowseTileWindow bt;
  BrowseTileController bt_ctrl;
  bool visible = true;
  auto renderBt = [&](bool attach_doc = true) {
    runImGuiFrame([&]() {
      bt_ctrl.processFrame({
          .window = &bt,
          .document = attach_doc ? &doc : nullptr,
          .history = attach_doc ? &doc : nullptr,
          .client_data = attach_doc ? &fx.cd : nullptr,
          .brushes = &fx.brushes, .mutable_brushes = &fx.brushes,
          .app_settings = &app_settings, .view_settings = &view_settings,
          .uniqueness_index = attach_doc ? &uid_index : nullptr,
          .active_session_id = attach_doc ? 1u : 0u,
          .p_visible = &visible, .show_notifications = false,
      });
    });
  };

  // Deferred instance_id selection picks non-topmost Sword
  doc.getSelectionService().selectTile(&map, pos_a);
  bt.selectEntityByInstanceId(sword_a_id);
  require(!bt.getSelectedTarget().isValid(),
          "deferred selection waits until render");
  renderBt();
  require(bt.getCurrentPosition() == pos_a &&
              bt.getSelectedTarget().kind == PropertyTargetKind::Item &&
              bt.getSelectedTarget().instance_id == sword_a_id,
          "deferred instance_id selection resolves exact non-topmost item");

  // Commit-on-deactivation: typing "1234" produces 0 commits mid-typing & 1 undo on Enter
  ImGuiWindow *props_child = findWindowContaining("##BrowseTilePropsScroll");
  require(props_child != nullptr, "##BrowseTilePropsScroll exists");
  const ImGuiID scope_id =
      ImHashStr("BrowseTileItemProps", 0, props_child->IDStack.back());
  const ImGuiID aid_widget_id = ImHashStr("##ActionId", 0, scope_id);

  ImGui::ActivateItemByID(aid_widget_id);
  renderBt();
  sendKey(ImGuiKey_Backspace, true);
  renderBt();
  sendKey(ImGuiKey_Backspace, false);
  for (const char ch : {'1', '2', '3', '4'}) {
    ImGui::GetIO().AddInputCharacter(static_cast<unsigned int>(ch));
    renderBt();
    require(tile_a->getItem(0)->getActionId() == 0u &&
                !doc.getHistoryManager().canUndo(),
            "multi-char typing must NOT commit mid-typing");
  }
  sendKey(ImGuiKey_Enter, true);
  renderBt();
  sendKey(ImGuiKey_Enter, false);
  renderBt();
  require(tile_a->getItem(0)->getActionId() == 1234u &&
              doc.getHistoryManager().canUndo(),
          "Enter commits Action ID in 1 undo step");

  // External undo/redo synchronizes edit buffers
  require(!doc.undo().empty() && !doc.getHistoryManager().canUndo() &&
              tile_a->getItem(0)->getActionId() == 0u,
          "undo reverts Action ID");
  renderBt();
  require(bt.getItemEdit().action_id == 0, "edit buffer refreshed after undo");
  require(!doc.redo().empty() && tile_a->getItem(0)->getActionId() == 1234u,
          "redo reapplies Action ID");
  renderBt();
  require(bt.getItemEdit().action_id == 1234,
          "edit buffer refreshed after redo");

  // Tile change resets selection and reloads buffers
  doc.getSelectionService().clear();
  doc.getSelectionService().selectTile(&map, pos_b);
  renderBt();
  require(bt.getCurrentPosition() == pos_b &&
              bt.getSelectedTarget().instance_id == coin_b_id &&
              bt.getSelectedTarget().instance_id != letter_a_id &&
              bt.getItemEdit().action_id == 777 &&
              bt.getItemEdit().count == 42,
          "tile change resets inspector target and reloads buffers");

  // Unloading map resets all inspector/selection/pending/validation state
  doc.getSelectionService().clear();
  doc.getSelectionService().selectTile(&map, pos_a);
  bt.selectEntityByInstanceId(sword_a_id);
  renderBt(false);
  require(!bt.getCurrentPosition().isValid() &&
              !bt.getSelectedTarget().isValid() &&
              bt.getItemEdit().action_id == 0 &&
              bt.getValidation().issues.empty(),
          "unloading map resets all BrowseTileWindow state cleanly");
  renderBt(true);
  require(bt.getCurrentPosition() == pos_a &&
              bt.getSelectedTarget().instance_id == letter_a_id,
          "unloading map clears queued deferred selection");
}

void testAdaptiveLayoutHeaderControlsCtaAndClippedTooltip() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  addBrowseTileCatalogItems(fx);

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos{14, 10, 7};
  auto house = std::make_unique<House>(1u);
  house->addTile(pos);
  map.addHouse(std::move(house));
  Tile *tile = map.getOrCreateTile(pos);
  tile->setHouseId(1u);
  tile->addFlag(TileFlag::ProtectionZone);
  tile->setGround(fx.makeItem(100));
  tile->addItem(fx.makeItem(2376)); // 0: Plain
  tile->addItem(fx.makeItem(1650)); // 1: Rotatable
  tile->addItem(fx.makeItem(1387)); // 2: Teleport
  tile->addItem(fx.makeItem(1988)); // 3: Container
  tile->addItem(fx.makeItem(35973));// 4: Podium
  tile->addItem(fx.makeItem(1950)); // 5: Writable
  tile->addItem(fx.makeItem(2589)); // 6: Depot
  tile->addItem(fx.makeItem(4444)); // 7: Long-named item
  tile->setCreature(std::make_unique<Creature>(
      "Ancient Overlord Dragon Champion", 60, 2, false));
  tile->setSpawn(std::make_unique<Spawn>(pos, 3));

  Services::AppSettings app_settings;
  Services::ViewSettings view_settings;
  BrowseTileWindow bt;
  BrowseTileController bt_ctrl;
  bool visible = true;
  std::optional<PropertyTarget> opened_props;

  auto renderAt = [&](ImVec2 sz) {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(sz, ImGuiCond_Always);
      bt_ctrl.processFrame({
          .window = &bt, .document = &doc,
          .history = &doc, .client_data = &fx.cd, .brushes = &fx.brushes,
          .mutable_brushes = &fx.brushes, .app_settings = &app_settings,
          .view_settings = &view_settings, .active_session_id = 42,
          .p_visible = &visible,
          .on_open_properties =
              [&](const PropertyTarget &t) { opened_props = t; },
          .show_notifications = false,
      });
    });
  };

  // Adaptive breakpoints + hysteresis + zero top bar & zero bottom footers
  const ImVec2 kNarrow{330.0f, 620.0f}, kWide{620.0f, 520.0f},
      kBottomDock{680.0f, 300.0f}, kWideShort{500.0f, 300.0f},
      kHyst{530.0f, 520.0f};
  doc.getSelectionService().addEntity(SelectionEntry::forItem(pos, 2u, 1387u));

  auto isRenderedWide = [&]() {
    ImGuiWindow *st = findWindowByLeaf("##BrowseTileStackPane");
    ImGuiWindow *in = findWindowByLeaf("##BrowseTileInspectorPane");
    require(st != nullptr && in != nullptr, "BrowseTile panes rendered");
    return in->Pos.x > st->Pos.x + 1.0f &&
           std::abs(in->Pos.y - st->Pos.y) <= 1.0f;
  };

  ApplyDocumentLightTheme();
  renderAt(kNarrow);
  require(!isRenderedWide(), "330x620 uses Narrow vertical split");
  renderAt(kHyst);
  require(!isRenderedWide(), "530x520 from Narrow stays Narrow (hysteresis)");
  renderAt(kWide);
  require(isRenderedWide(), "620x520 switches to Wide horizontal split");
  renderAt(kHyst);
  require(isRenderedWide(), "530x520 from Wide stays Wide (hysteresis)");
  renderAt(kNarrow);
  require(!isRenderedWide(), "330x620 switches back to Narrow");
  renderAt(kWideShort);
  require(isRenderedWide(), "500x300 wide-short dock switches to Wide");
  renderAt(kBottomDock);
  require(isRenderedWide(), "680x300 bottom dock uses Wide");

  for (const ImVec2 &sz : {kNarrow, kWide}) {
    ApplyDocumentDarkTheme();
    renderAt(sz);
    ApplyDocumentLightTheme();
    renderAt(sz);
    ImGuiWindow *bt_win = findWindowByLeaf("Tile Properties###BrowseTile");
    ImGuiWindow *st_pane = findWindowByLeaf("##BrowseTileStackPane");
    ImGuiWindow *in_pane = findWindowByLeaf("##BrowseTileInspectorPane");
    ImGuiWindow *st_list = findWindowByLeaf("##BrowseTileStackList");
    ImGuiWindow *pr_sc = findWindowByLeaf("##BrowseTilePropsScroll");
    require(bt_win && st_pane && in_pane && st_list && pr_sc,
            "Tile Properties panes and views exist");
    const float hdr_h = std::max(30.0f, ImGui::GetFrameHeight() + 7.0f);
    require(std::abs(st_pane->Pos.y - bt_win->InnerRect.Min.y) <= 1.0f &&
                std::abs((st_pane->Size.y - hdr_h) - st_list->Size.y) <= 1.0f &&
                std::abs((in_pane->Size.y - hdr_h) - pr_sc->Size.y) <= 1.0f,
            "zero top bar and zero bottom footers at Narrow & Wide sizes");
  }

  // Standardized "Properties" header CTA across every entity type + click emit
  require(BrowseTileWindow::kInspectorCtaLabel == "Properties",
          "BrowseTileWindow inspector header CTA constant must be 'Properties'");
  auto checkCta = [&]() { renderAt(kWide); };
  doc.getSelectionService().clear();
  checkCta();
  doc.getSelectionService().addEntity(SelectionEntry::forGround(pos, 100u));
  checkCta();
  for (size_t i = 0u; i < 7u; ++i) {
    doc.getSelectionService().clear();
    doc.getSelectionService().addEntity(SelectionEntry::forItem(
        pos, static_cast<uint32_t>(i), tile->getItem(i)->getServerId()));
    checkCta();
  }
  doc.getSelectionService().clear();
  doc.getSelectionService().addEntity(SelectionEntry::forCreature(pos));
  checkCta();
  doc.getSelectionService().clear();
  doc.getSelectionService().addEntity(SelectionEntry::forSpawn(pos));
  checkCta();

  ImGuiWindow *in_pane = findWindowByLeaf("##BrowseTileInspectorPane");
  const float hdr_h = std::max(30.0f, ImGui::GetFrameHeight() + 7.0f);
  opened_props.reset();
  auto stepWide = [&]() { renderAt(kWide); };
  clickScreenPos(stepWide, in_pane->InnerRect.Max.x - 36.0f,
                 in_pane->InnerRect.Min.y + hdr_h * 0.5f);
  require(opened_props.has_value() &&
              opened_props->kind == PropertyTargetKind::Spawn,
          "clicking right-header Properties CTA emits on_open_properties");

  // Items header 4 Zone flags (house PZ lock + NoPvP toggle) + Delete Spawn & advance focus
  ImGuiWindow *st_pane = findWindowByLeaf("##BrowseTileStackPane");
  const float btn_sz = std::max(22.0f, hdr_h - 8.0f);
  constexpr float flag_gap = 3.0f;
  constexpr float sep_total = 9.0f;
  const float right_total =
      btn_sz * 4.0f + flag_gap * 3.0f + sep_total + btn_sz;
  const float flags_x0 = st_pane->InnerRect.Max.x - 8.0f - right_total;
  const float flag_y = st_pane->InnerRect.Min.y + hdr_h * 0.5f;

  clickScreenPos(stepWide, flags_x0 + btn_sz * 0.5f, flag_y); // PZ locked
  require(map.getTile(pos)->hasFlag(TileFlag::ProtectionZone),
          "PZ flag on house tile stays locked enabled in Items header");
  clickScreenPos(stepWide, flags_x0 + (btn_sz + flag_gap) + btn_sz * 0.5f,
                 flag_y); // NoPvP
  require(map.getTile(pos)->hasFlag(TileFlag::NoPvp) && doc.canUndo() &&
              !doc.undo().empty() && !map.getTile(pos)->hasFlag(TileFlag::NoPvp),
          "NoPvP flag toggle in Items header commits and undoes cleanly");

  // Select whole tile & focus Spawn so deleting Spawn keeps tile selected and advances focus
  doc.getSelectionService().clear();
  doc.getSelectionService().selectTile(&map, pos);
  bt.selectEntityByInstanceId(map.getTile(pos)->getSpawn()->getInstanceId());
  renderAt(kWide);
  require(bt.getSelectedTarget().kind == PropertyTargetKind::Spawn,
          "Spawn must be selected before clicking header Delete");
  clickScreenPos(stepWide, st_pane->InnerRect.Max.x - 8.0f - btn_sz * 0.5f,
                 flag_y); // Delete Spawn
  renderAt(kWide);
  require(!map.getTile(pos)->hasSpawn() && bt.getSelectedTarget().isValid() &&
              bt.getSelectedTarget().kind != PropertyTargetKind::Spawn &&
              !doc.undo().empty() && map.getTile(pos)->hasSpawn(),
          "Items header Delete trash removes Spawn, advances focus, and undoes cleanly");

  // BrowseTileFrameChrome::renderInspectorHeader clipped-title mouse-hover tooltip
  Tile *live_tile = map.getTile(pos);
  const PropertyTarget long_item_tgt{PropertyTargetKind::Item, pos,
                                     live_tile->getItem(7)->getInstanceId(), {}};
  const PropertyTarget short_item_tgt{PropertyTargetKind::Item, pos,
                                      live_tile->getItem(0)->getInstanceId(), {}};
  const PropertyTarget long_cr_tgt{PropertyTargetKind::Creature, pos,
                                   live_tile->getCreature()->getInstanceId(), {}};
  const BrowseTile::ChromeRenderContext chrome_ctx{
      .map = &map, .tile = live_tile, .tile_pos = pos, .client_data = &fx.cd,
      .has_session = true};

  ImGuiIO &io = ImGui::GetIO();
  for (const ThemeType theme :
       {ThemeType::DocumentLight, ThemeType::DocumentDark}) {
    ApplyTheme(theme);
    auto runHdr = [&](const PropertyTarget &tgt, float hdr_w, ImVec2 mp) {
      io.AddMousePosEvent(mp.x, mp.y);
      bool tip = false;
      runImGuiFrame([&]() {
        ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(hdr_w, 80.0f), ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("##InspHdrTip", nullptr, ImGuiWindowFlags_NoDecoration);
        (void)BrowseTile::FrameChrome::renderInspectorHeader(
            chrome_ctx, tgt, {.can_open_properties = true}, hdr_w, 32.0f);
        tip = isTooltipActiveThisFrame();
        ImGui::End();
        ImGui::PopStyleVar(1);
      });
      return tip;
    };
    (void)runHdr(long_item_tgt, 190.0f, ImVec2(0.0f, 0.0f));
    require(!runHdr(long_item_tgt, 190.0f, ImVec2(0.0f, 0.0f)),
            "clipped header title must not show tooltip when mouse is away");
    (void)runHdr(long_item_tgt, 190.0f, ImVec2(82.0f, 56.0f));
    require(runHdr(long_item_tgt, 190.0f, ImVec2(82.0f, 56.0f)),
            "hovering clipped item title must show full-title tooltip");
    (void)runHdr(long_cr_tgt, 190.0f, ImVec2(82.0f, 56.0f));
    require(runHdr(long_cr_tgt, 190.0f, ImVec2(82.0f, 56.0f)),
            "hovering clipped creature title must show full-title tooltip");
    (void)runHdr(short_item_tgt, 380.0f, ImVec2(82.0f, 56.0f));
    require(!runHdr(short_item_tgt, 380.0f, ImVec2(82.0f, 56.0f)),
            "unclipped short title must not show redundant tooltip");
  }
}

void testControllerSyncWarningSurfacingAndMidFrameDelete() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos_a{6, 6, 7}, pos_b{14, 14, 7}, pos_unrel{25, 25, 7},
      del_pos{28, 28, 7};
  Tile *t_unrel = map.getOrCreateTile(pos_unrel);
  t_unrel->setGround(fx.makeItem(100));
  Tile *t_b = map.getOrCreateTile(pos_b);
  t_b->setGround(fx.makeItem(100));
  auto ext_sw = fx.makeItem(2376);
  ext_sw->setUniqueId(6000);
  t_b->addItem(std::move(ext_sw));
  Tile *t_a = map.getOrCreateTile(pos_a);
  t_a->setGround(fx.makeItem(100));
  t_a->addItem(fx.makeItem(2376));
  const uint64_t sword_a_id = t_a->getItem(0)->getInstanceId();

  PropertyUniquenessIndex uid_index;
  uid_index.rebuild(map);
  doc.setUniquenessIndex(&uid_index);

  std::optional<Position> jumped_to;
  Services::AppSettings app_settings;
  Services::ViewSettings view_settings;
  Services::UserFeedback::FeedbackService feedback;
  FeedbackModalHost modal_host;
  BrowseTileWindow bt;
  BrowseTileController bt_ctrl;
  bool visible = true;
  const ImVec2 kWide{660.0f, 540.0f};

  auto step = [&]() {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(kWide, ImGuiCond_Always);
      bt_ctrl.processFrame({
          .window = &bt, .document = &doc,
          .history = &doc, .client_data = &fx.cd, .brushes = &fx.brushes,
          .mutable_brushes = &fx.brushes, .app_settings = &app_settings,
          .view_settings = &view_settings, .uniqueness_index = &uid_index,
          .active_session_id = 55, .p_visible = &visible,
          .on_jump_to_pos = [&](const Position &p) { jumped_to = p; },
          .show_notifications = false, .feedback = &feedback,
      });
      modal_host.render(feedback);
    });
  };

  // Unrelated-tile mutation preserves in-progress edit & validation
  doc.getSelectionService().addEntity(SelectionEntry::forItem(pos_a, 0u, 2376u));
  step();
  require(bt.getSelectedTarget().instance_id == sword_a_id, "selected sword_a");
  ImGuiWindow *props_sc = findWindowByLeaf("##BrowseTilePropsScroll");
  const ImGuiID scope_id =
      ImHashStr("BrowseTileItemProps", 0, props_sc->IDStack.back());
  const ImGuiID aid_id = ImHashStr("##ActionId", 0, scope_id);
  const ImGuiID uid_id = ImHashStr("##UniqueId", 0, scope_id);

  auto typeIntoField = [&](ImGuiID wid, const char *digits) {
    ImGui::FocusWindow(props_sc);
    ImGui::ActivateItemByID(wid);
    step();
    sendKey(ImGuiKey_Backspace, true);
    step();
    sendKey(ImGuiKey_Backspace, false);
    step();
    for (const char *p = digits; *p != '\0'; ++p) {
      ImGui::GetIO().AddInputCharacter(static_cast<unsigned int>(*p));
      step();
    }
    sendKey(ImGuiKey_Enter, true);
    step();
    sendKey(ImGuiKey_Enter, false);
    step();
  };

  typeIntoField(aid_id, "50");
  require(bt.getItemEdit().action_id == 50 && bt.getValidation().hasErrors(),
          "invalid AID 50 populates validation error");
  t_unrel->addItem(fx.makeItem(2376));
  map.markChanged();
  doc.bumpEpoch();
  step();
  require(bt.getItemEdit().action_id == 50 && bt.getValidation().hasErrors(),
          "unrelated tile mutation must NOT wipe in-progress edit or validation");
  t_a->getItem(0)->setActionId(321);
  map.markChanged();
  doc.bumpEpoch();
  step();
  require(bt.getItemEdit().action_id == 321 && bt.getValidation().issues.empty(),
          "inspected entity mutation reloads buffer and clears validation");

  // BrowseTileController surfaces DuplicateUniqueId + Go To Conflict + Save Anyway
  typeIntoField(uid_id, "6000");
  require(modal_host.isModalOpen() && bt_ctrl.hasPendingWarning() &&
              feedback.frontModal() != nullptr &&
              feedback.frontModal()->title == "Duplicate Unique ID" &&
              t_a->getItem(0)->getUniqueId() == 0u,
          "BrowseTileController surfaces DuplicateUniqueId warning");
  jumped_to.reset();
  tapPopupButton(step, 1); // Go To Conflict
  require(!modal_host.isModalOpen() && jumped_to == pos_b &&
              t_a->getItem(0)->getUniqueId() == 0u,
          "Go To Conflict jumps without committing");

  // External mutation on the SAME live item while confirm dialog is open aborts
  // the stale pending commit instead of overwriting the newer map edit.
  typeIntoField(uid_id, "6000");
  require(modal_host.isModalOpen() && bt_ctrl.hasPendingWarning(),
          "warning re-opened for staleness guard test");
  t_a->getItem(0)->setActionId(777);
  map.markChanged();
  doc.bumpEpoch();
  tapPopupButton(step, 0); // Save Anyway on stale item
  require(!modal_host.isModalOpen() && !bt_ctrl.hasPendingWarning() &&
              t_a->getItem(0)->getActionId() == 777u &&
              t_a->getItem(0)->getUniqueId() == 0u &&
              bt.getItemEdit().action_id == 777 &&
              bt.getItemEdit().unique_id == 0,
          "external mutation while confirm dialog is open must abort stale commit");

  // Unrelated-tile mutation while confirm dialog is open still allows commit.
  typeIntoField(uid_id, "6000");
  require(modal_host.isModalOpen(), "warning re-opened for unrelated-tile commit");
  t_unrel->addItem(fx.makeItem(2376));
  map.markChanged();
  doc.bumpEpoch();
  tapPopupButton(step, 0); // Save Anyway
  require(!modal_host.isModalOpen() && t_a->getItem(0)->getUniqueId() == 6000u &&
              t_a->getItem(0)->getActionId() == 777u &&
              uid_index.findConflict(6000, pos_a,
                                     t_a->getItem(0)->getInstanceId()) ==
                  pos_b &&
              uid_index.findConflict(6000, pos_b,
                                     t_b->getItem(0)->getInstanceId()) == pos_a,
          "Save Anyway commits UID after unrelated-tile edit and updates index");

  // Same-frame tile deletion survival between stack pane and inspector pane
  map.getOrCreateTile(del_pos)->setGround(fx.makeItem(100));
  doc.getSelectionService().clear();
  doc.getSelectionService().addEntity(SelectionEntry::forGround(del_pos, 100u));
  step();
  require(bt.getCurrentPosition() == del_pos, "inspecting del_pos");

  bool mid_frame_deleted = false;
  auto runDelFrame = [&]() {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(kWide, ImGuiCond_Always);
      (void)bt.render(
          {.session_id = 55, .map = &map, .selection = &doc.getSelectionService(),
           .client_data = &fx.cd, .brushes = &fx.brushes,
           .app_settings = &app_settings, .view_settings = &view_settings,
           .map_mutation_epoch = doc.getMapMutationEpoch(), .has_session = true,
           .on_action = [&](const BrowseTileWindow::FrameAction &act) {
             if (act.delete_target.has_value()) {
               map.removeTile(del_pos);
               doc.getSelectionService().clear();
               mid_frame_deleted = true;
             }
           }},
          &visible);
    });
  };
  runDelFrame();
  ImGuiWindow *st_pane = findWindowByLeaf("##BrowseTileStackPane");
  const float hdr_h = std::max(30.0f, ImGui::GetFrameHeight() + 7.0f);
  const float btn_sz = std::max(22.0f, hdr_h - 8.0f);
  clickScreenPos(runDelFrame, st_pane->InnerRect.Max.x - 8.0f - btn_sz * 0.5f,
                 st_pane->InnerRect.Min.y + hdr_h * 0.5f);
  require(mid_frame_deleted && map.getTile(del_pos) == nullptr &&
              !bt.getCurrentPosition().isValid() &&
              !bt.getSelectedTarget().isValid(),
          "mid-frame tile deletion between stack & inspector panes must survive cleanly");
}

} // namespace

TME_TEST_MAIN(BrowseTileUiTests) {
  try {
    testLifecycleDeferredSelectionAndCommitOnDeactivate();
    testAdaptiveLayoutHeaderControlsCtaAndClippedTooltip();
    testControllerSyncWarningSurfacingAndMidFrameDelete();
    std::cout << "BrowseTileUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "BrowseTileUiTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
