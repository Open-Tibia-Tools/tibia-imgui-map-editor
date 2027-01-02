#pragma once

#include "Controllers/HotkeyController.h"
#include "Core/ISessionTabProvider.h"
#include "Domain/ChunkedMap.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/Cards/MapCardOverlay.h"
#include "Services/ClientDataService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/ViewSettings.h"
#include "Tests/MapCardInteractionCases.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/BrushTooltipLayout.h"
#include "UI/Map/MapPanel.h"
#include "UI/Map/MapViewCamera.h"
#include "UI/Widgets/PaletteTooltipPainter.h"
#include "UI/Windows/IngameBoxWindow.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

namespace MapCardDeckAndChordCases {

using namespace MapEditor;
using namespace MapEditor::Core::Tooltips;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::Services::Tooltips;
using namespace MapEditor::UI;

inline void check(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

class EmptyTabProvider final : public Core::ISessionTabProvider {
public:
  Core::IMapDocumentView *getActiveDocumentView() override { return nullptr; }
  const Core::IMapDocumentView *getActiveDocumentView() const override { return nullptr; }
  Core::ISessionHistoryView *getActiveHistoryView() override { return nullptr; }
  const Core::ISessionHistoryView *getActiveHistoryView() const override { return nullptr; }
  Core::ISessionPasteView *getActivePasteView() override { return nullptr; }
  const Core::ISessionPasteView *getActivePasteView() const override { return nullptr; }
  Services::ClipboardService *getClipboardService() override { return nullptr; }
  const Services::ClipboardService *getClipboardService() const override { return nullptr; }
  Core::IEditorSessionView *getActiveSession() override { return nullptr; }
  const Core::IEditorSessionView *getActiveSession() const override { return nullptr; }
  int getTabCount() const override { return 0; }
  Core::IEditorSessionView *getSession(int) override { return nullptr; }
  const Core::IEditorSessionView *getSession(int) const override { return nullptr; }
  int getActiveTabIndex() const override { return -1; }
  void setActiveTab(int) override {}
};

inline void initHeadlessFonts() {
  ImGui::GetIO().FontDefault = ImGui::GetIO().Fonts->AddFontDefault();
  unsigned char *px = nullptr;
  int fw = 0, fh = 0;
  ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&px, &fw, &fh);
  Typography::setBaseSize(15.0f);
}

inline void testCompactHeaderAndHoldYHud() {
  auto measure = [](TooltipTextRole role, std::string_view text) {
    return static_cast<float>(text.size()) *
           ((role == TooltipTextRole::Title) ? 8.0f : 6.5f);
  };

  TooltipCardData legacy;
  legacy.title = "Loot Bag";
  legacy.subtitle = "Item | #11698";
  legacy.accent = TooltipCardAccent::Item;
  const auto legacy_lay = computeTooltipCardLayout(
      legacy, measure, 1.0f,
      {.tileSize = 32.0f,
       .textMetrics = TooltipTextMetrics{18.0f, 16.0f},
       .stackSectionsVertically = true,
       .compactHeader = false});

  TooltipCardData slim;
  slim.title = "Loot Bag";
  slim.headerRightPill = "#11698";
  slim.accent = TooltipCardAccent::Item;
  const auto slim_lay = computeTooltipCardLayout(
      slim, measure, 1.0f,
      {.tileSize = 32.0f,
       .textMetrics = TooltipTextMetrics{18.0f, 16.0f},
       .stackSectionsVertically = true,
       .compactHeader = true});
  check(legacy_lay.height - slim_lay.height >= 12.0f,
        "Slim compact header must be >= 12px shorter than legacy 2-line header");

  TooltipCardData long_title_card;
  long_title_card.title = "Extremely Long Magic Forcefield Card Title";
  long_title_card.headerRightPill = "#1949";
  long_title_card.accent = TooltipCardAccent::Teleport;
  const auto pill_lay = computeTooltipCardLayout(
      long_title_card, measure, 1.0f,
      {.tileSize = 32.0f,
       .textMetrics = TooltipTextMetrics{18.0f, 16.0f},
       .maxCardWidth = 600.0f,
       .stackSectionsVertically = true,
       .compactHeader = true});
  check(pill_lay.headerRightPillRect.has_value(),
        "Header right pill rect must be computed");
  const float title_end =
      pill_lay.titleX + measure(TooltipTextRole::Title, long_title_card.title);
  check(pill_lay.headerRightPillRect->x >= title_end + 5.9f,
        "Header right pill must never overlap long title");

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  initHeadlessFonts();

  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    renderTooltipLayout(dl, ImVec2(20.0f, 20.0f), long_title_card, pill_lay,
                        TooltipPaintContext{.isLightTheme = false});
    renderTooltipLayout(dl, ImVec2(20.0f, 140.0f), long_title_card, pill_lay,
                        TooltipPaintContext{.isLightTheme = true});
    check(dl->VtxBuffer.Size > 0, "Compact pill card must render in Dark & Light themes");
  });

  // Hold-Y HUD must render even when show_tooltips == false AND zoom == Hidden.
  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  MapViewCamera cam;
  cam.setViewport({0.0f, 0.0f}, {1280.0f, 800.0f});
  cam.setZoom(0.10f);
  ViewSettings vs;
  vs.show_tooltips = false;
  MapCardOverlay overlay;
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const int before = dl->VtxBuffer.Size;
    overlay.render(MapCardRenderParams{
        .draw_list = dl,
        .camera = &cam,
        .map = &map,
        .view_settings = &vs,
        .chord_hud = MapCardChordHudState{
            .visible = true,
            .pending_prefix = 1u,
            .last_toggled_slot = BuiltinMapCardSlots::kTeleports,
            .last_toggled_enabled = false,
        },
    });
    check(dl->VtxBuffer.Size > before,
          "Hold-Y HUD must emit vertices even when show_tooltips=false and zoom=Hidden");
  });
}

inline void testAccordionDeckStackHysteresisAndActions() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 1100.0f));
  initHeadlessFonts();

  TestHarness::CanvasTestHarness fx;
  MapCardInteractionCases::configureInteractionCatalog(fx.cd);

  ItemType coin;
  coin.server_id = coin.client_id = 3031;
  coin.name = "gold coin";
  coin.flags = ItemFlag::Stackable;
  ItemType bag;
  bag.server_id = bag.client_id = 11698;
  bag.name = "loot bag";
  bag.group = ItemGroup::Container;
  bag.item_type = ItemTypeEnum::Container;
  bag.volume = 60;
  ItemType depot;
  depot.server_id = depot.client_id = 2589;
  depot.name = "depot";
  depot.group = ItemGroup::Container;
  depot.item_type = ItemTypeEnum::Depot;
  ItemType door;
  door.server_id = door.client_id = 1210;
  door.name = "wooden door";
  door.group = ItemGroup::Door;
  ItemType statue;
  statue.server_id = statue.client_id = 3705;
  statue.name = "statue";
  fx.cd.setItems({*fx.cd.getItemTypeByServerId(100),
                  *fx.cd.getItemTypeByServerId(2821),
                  *fx.cd.getItemTypeByServerId(1949),
                  coin, bag, depot, door, statue});

  ChunkedMap *map = fx.map();
  // Part A: 2-card tile must NOT collapse into a deck.
  const Position two_pos{14, 14, 7};
  (void)map->upsertWaypoint("WpOne", two_pos);
  (void)map->upsertWaypoint("WpTwo", two_pos);

  // Part B: 6-card tile with tall 38-item container tucked behind short statue card.
  const Position deck_pos{18, 18, 7};
  Tile *tile = map->getOrCreateTile(deck_pos);
  auto g = std::make_unique<Item>(100);
  g->setType(fx.cd.getItemTypeByServerId(100));
  tile->setGround(std::move(g));

  auto lb = std::make_unique<Item>(11698);
  lb->setType(fx.cd.getItemTypeByServerId(11698));
  for (int i = 0; i < 38; ++i) {
    auto c = std::make_unique<Item>(3031, 50);
    c->setType(fx.cd.getItemTypeByServerId(3031));
    lb->addContainerItem(std::move(c));
  }
  tile->addItem(std::move(lb));

  auto book = std::make_unique<Item>(2821);
  book->setType(fx.cd.getItemTypeByServerId(2821));
  std::string book_text;
  for (int i = 1; i <= 15; ++i) {
    if (i > 1) book_text.push_back('\n');
    book_text += "Line " + std::to_string(i) + " readable scroll";
  }
  book->setText(book_text);
  tile->addItem(std::move(book));
  const uint64_t book_id = tile->getItems().back()->getInstanceId();

  auto tp = std::make_unique<Item>(1949);
  tp->setType(fx.cd.getItemTypeByServerId(1949));
  tp->setTeleportDestination(Position{30, 30, 7});
  tile->addItem(std::move(tp));
  const uint64_t tp_id = tile->getItems().back()->getInstanceId();
  check(book_id != 0u && tp_id != 0u, "Assigned item instance_ids must be non-zero");

  auto dp = std::make_unique<Item>(2589);
  dp->setType(fx.cd.getItemTypeByServerId(2589));
  tile->addItem(std::move(dp));

  auto dr = std::make_unique<Item>(1210);
  dr->setType(fx.cd.getItemTypeByServerId(1210));
  dr->setDoorId(5u);
  tile->addItem(std::move(dr));

  auto st = std::make_unique<Item>(3705);
  st->setType(fx.cd.getItemTypeByServerId(3705));
  st->setActionId(100u);
  tile->addItem(std::move(st));

  fx.viewSettings.show_tooltips = true;
  fx.viewSettings.show_waypoints = true;

  auto host_owned = std::make_unique<MapCardInteractionCases::OverlayHostAdapter>();
  auto *host = host_owned.get();
  MapPanel panel(std::move(host_owned));
  panel.setViewSettings(fx.viewSettings);
  panel.setEditorSession(fx.session());
  panel.setCurrentFloor(7);
  panel.setZoom(1.0f);
  panel.centerOnTile(Position{deck_pos.x, deck_pos.y - 13, 7});

  Rendering::RenderState state;
  Rendering::MapRenderer renderer(&fx.cd, nullptr);

  auto stepPanel = [&]() {
    TestHarness::runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
      ImGui::SetNextWindowSize(ImVec2(1280.0f, 1100.0f));
      ImGui::Begin("DeckHost", nullptr, ImGuiWindowFlags_NoDecoration);
      panel.render(map, state, &renderer);
      (void)panel.renderCardContextMenu(
          MapCardContextMenu::RenderContext{.document = fx.session()});
      ImGui::End();
    });
  };

  ImGui::GetIO().AddMousePosEvent(5.0f, 5.0f);
  stepPanel();
  stepPanel();
  check(!host->overlay.getExpandedDeckAnchor().has_value(),
        "2-card tile and unhovered 6-card deck must stay unexpanded");

  // Measure vertical span of collapsed 6-card deck and verify zero protrusion below front card.
  const glm::vec2 ts = panel.tileToScreen(deck_pos);
  const float cx = ts.x + 16.0f;
  const float front_bottom_y = ts.y - 8.0f;
  check(!host->overlay.hitTestMapCard({cx, front_bottom_y + 2.0f}).has_value() &&
            !host->overlay.hitTestMapCard({cx, front_bottom_y + 50.0f}).has_value(),
        "Tall tucked container card must NEVER protrude below collapsed front card");

  float col_min_y = 1e9f, col_max_y = -1e9f;
  glm::vec2 front_pt{cx, front_bottom_y - 10.0f};
  for (float y = ts.y - 10.0f; y >= 0.0f; y -= 2.0f) {
    if (const auto h = host->overlay.hitTestMapCard({cx, y});
        h.has_value() && h->anchor == deck_pos) {
      col_min_y = std::min(col_min_y, y);
      col_max_y = std::max(col_max_y, y);
    }
  }
  const float collapsed_h = col_max_y - col_min_y;
  check(collapsed_h > 40.0f, "Collapsed deck must have visible front + spines");

  // Hover front card -> expands full 6-card fan.
  ImGui::GetIO().AddMousePosEvent(front_pt.x, front_pt.y);
  stepPanel();
  stepPanel();
  check(host->overlay.getExpandedDeckAnchor() == std::optional<Position>{deck_pos} &&
            host->overlay.getDeckExpandProgress() == 1.0f,
        "Hovering collapsed 6-card deck must expand it");

  float exp_min_y = 1e9f, exp_max_y = -1e9f;
  float last_gap_y = -1.0f;
  bool prev_hit = false;
  glm::vec2 book_pt{}, tp_pt{};
  bool found_book = false, found_tp = false;
  for (float y = front_bottom_y - 4.0f; y >= -400.0f; y -= 2.0f) {
    const auto h = host->overlay.hitTestMapCard({cx, y});
    const bool is_deck_hit = h.has_value() && h->anchor == deck_pos;
    if (is_deck_hit) {
      exp_min_y = std::min(exp_min_y, y);
      exp_max_y = std::max(exp_max_y, y);
      if (h->interaction.properties_target.instance_id == book_id) {
        book_pt = {cx, y};
        found_book = true;
      }
      if (h->interaction.properties_target.instance_id == tp_id) {
        tp_pt = {cx, y};
        found_tp = true;
      }
    } else if (prev_hit && last_gap_y < 0.0f && y < exp_max_y - 10.0f) {
      last_gap_y = y;
    }
    prev_hit = is_deck_hit;
  }
  const float expanded_h = exp_max_y - exp_min_y;
  check(collapsed_h < expanded_h * 0.45f,
        "Collapsed 6-card deck height must be < 45% of expanded height");
  check(found_book && found_tp && last_gap_y > 0.0f,
        "Expanded fan must expose distinct mid-fan book & teleport cards with inter-card gaps");

  // Crossing the 6px inter-card gap must keep fan open (hysteresis).
  ImGui::GetIO().AddMousePosEvent(cx, last_gap_y);
  stepPanel();
  check(host->overlay.getExpandedDeckAnchor() == std::optional<Position>{deck_pos},
        "Hovering inter-card 6px gap must keep deck expanded (hysteresis)");

  // 1x LMB single-click on mid-fan book emits OpenPropertiesAction with exact book_id.
  ImGui::GetIO().AddMousePosEvent(book_pt.x, book_pt.y);
  stepPanel();
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
  stepPanel();
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
  stepPanel();
  const MapContextAction click_act = panel.takePendingCardAction();
  const auto *open_act = std::get_if<ContextActions::OpenPropertiesAction>(&click_act);
  check(open_act != nullptr && open_act->target.instance_id == book_id,
        "Single-clicking mid-fan book must emit OpenPropertiesAction(book_id)");

  // RMB on mid-fan teleport pins deck open even while canvas_hovered == false.
  ImGui::GetIO().AddMousePosEvent(tp_pt.x, tp_pt.y);
  stepPanel();
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
  stepPanel();
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
  stepPanel();
  check(PropertiesUiTestSupport::activePopupWindow() != nullptr &&
            host->overlay.getExpandedDeckAnchor() == std::optional<Position>{deck_pos} &&
            host->overlay.getPinnedMapCard().has_value(),
        "RMB on mid-fan teleport must open menu and keep deck pinned open");
  panel.closeCardContextMenu();
  stepPanel();
}

inline void testHotkeyControllerMapCardChords() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));
  initHeadlessFonts();

  HotkeyRegistry reg;
  reg.registerBinding(HotkeyBinding{
      .action_id = std::string(Domain::Actions::SHOW_TOOLTIPS),
      .key = Core::KeyCode::Y,
      .mods = Core::KeyMod::None,
      .category = "View",
  });
  ViewSettings vs;
  IngameBoxWindow ingame_box;
  EmptyTabProvider tabs;
  auto host = std::make_unique<MapCardInteractionCases::OverlayHostAdapter>();
  MapPanel panel(std::move(host));
  AppLogic::HotkeyController ctrl(reg, vs, &panel, ingame_box, tabs);

  auto stepKeys = [&]() {
    TestHarness::runImGuiFrame([&]() { ctrl.processImGuiInput(true); });
  };

  // 1. Tap Y toggles Master Switch true -> false -> true.
  check(vs.show_tooltips, "show_tooltips defaults true");
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, true);
  stepKeys();
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, false);
  stepKeys();
  check(!vs.show_tooltips, "Tapping Y must flip show_tooltips true -> false");
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, true);
  stepKeys();
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, false);
  stepKeys();
  check(vs.show_tooltips, "Tapping Y again must flip show_tooltips false -> true");

  // 2. Y+3 toggles Teleports immediately without toggling Master Switch.
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, true);
  stepKeys();
  ImGui::GetIO().AddKeyEvent(ImGuiKey_3, true);
  stepKeys();
  check(!vs.map_card_filters.isSlotEnabled(BuiltinMapCardSlots::kTeleports),
        "Y+3 must disable Teleports slot immediately");
  ImGui::GetIO().AddKeyEvent(ImGuiKey_3, false);
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, false);
  stepKeys();
  check(vs.show_tooltips, "Releasing Y after chord must NOT toggle Master Switch");

  // 3. Y+1 then 0 toggles Town Temples (#10) without toggling Items (#1).
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, true);
  stepKeys();
  ImGui::GetIO().AddKeyEvent(ImGuiKey_1, true);
  stepKeys();
  ImGui::GetIO().AddKeyEvent(ImGuiKey_1, false);
  ImGui::GetIO().AddKeyEvent(ImGuiKey_0, true);
  stepKeys();
  check(!vs.map_card_filters.isSlotEnabled(BuiltinMapCardSlots::kTowns) &&
            vs.map_card_filters.isSlotEnabled(BuiltinMapCardSlots::kItems),
        "Y+1 then 0 must toggle Town Temples (#10) without toggling Items (#1)");
  ImGui::GetIO().AddKeyEvent(ImGuiKey_0, false);
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, false);
  stepKeys();
  check(vs.show_tooltips, "Releasing Y after Y+10 must NOT toggle Master Switch");
}

inline void testHoldYHudClicksAndNoMasterToggleOnRelease() {
  class HudOverlayHostAdapter final : public IMapOverlayHost {
  public:
    MapCardOverlay overlay;
    MapCardChordHudState hud_state{};

    void setTechnicalItemRegistry(
        const Services::TechnicalItemRegistry *) override {}
    void setGpuContext(Rendering::GpuDevice *, Rendering::GpuPipelineCache *,
                       Rendering::GpuStagingRing *,
                       Rendering::GpuFrameContext *) override {}
    void releaseGpuResources() override {}
    void setActiveZoneId(uint16_t) noexcept override {}
    void setLODMode(bool enabled) override { overlay.setLODMode(enabled); }
    void bindSession(const OverlaySessionBinding &binding) override {
      if (binding.clearCaches) {
        overlay.clearCache();
      }
    }
    [[nodiscard]] bool
    isPointOverStatusOverlay(const glm::vec2 &) const noexcept override {
      return false;
    }
    [[nodiscard]] std::optional<MapCardHitInfo>
    hitTestMapCard(const glm::vec2 &screen_pos) const override {
      return overlay.hitTestMapCard(screen_pos);
    }
    [[nodiscard]] bool
    isPointOverMapCardHud(const glm::vec2 &screen_pos) const noexcept override {
      return overlay.isPointOverFilterHud(screen_pos);
    }
    bool handleMapCardHudClick(const glm::vec2 &screen_pos,
                               Services::ViewSettings &view_settings,
                               uint8_t &out_slot) noexcept override {
      return overlay.handleFilterHudClick(screen_pos, view_settings, out_slot);
    }
    void setPinnedMapCard(std::optional<uint64_t> card_token) noexcept override {
      overlay.setPinnedMapCard(card_token);
    }
    [[nodiscard]] std::span<const MapCardSlotDescriptor>
    getRegisteredMapCardSlots() const noexcept override {
      return overlay.getRegistry().getRegisteredSlots();
    }
    void setMapCardChordHudState(
        const MapCardChordHudState &state) noexcept override {
      hud_state = state;
      overlay.setChordHudState(state);
    }
    void renderSelectionOverlays(const SelectionOverlayRequest &) override {}
    void renderWorldOverlays(const WorldOverlayRequest &req) override {
      overlay.render(MapCardRenderParams{
          .draw_list = req.drawList,
          .camera = req.camera,
          .map = req.map,
          .client_data = req.clientData,
          .view_settings = req.viewSettings,
          .mouse_pos = req.mousePos,
          .canvas_hovered = req.canvasHovered,
          .ui_animation_mode = UiAnimationMode::Off,
      });
    }
    void renderPreviewOverlay(const PreviewOverlayRequest &) override {}
    void renderCursorBadge(const CursorBadgeRequest &) override {}
    void renderTeleportPickOverlay(const TeleportPickOverlayRequest &) override {}
    void renderStatusOverlay(const StatusOverlayRequest &) override {}
  };

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  initHeadlessFonts();
  ImGui::GetIO().DeltaTime = 0.05f;

  TestHarness::CanvasTestHarness fx;
  MapCardInteractionCases::configureInteractionCatalog(fx.cd);
  ChunkedMap *map = fx.map();
  fx.viewSettings.show_tooltips = true;

  HotkeyRegistry reg;
  reg.registerBinding(HotkeyBinding{
      .action_id = std::string(Domain::Actions::SHOW_TOOLTIPS),
      .key = Core::KeyCode::Y,
      .mods = Core::KeyMod::None,
      .category = "View",
  });
  IngameBoxWindow ingame_box;
  EmptyTabProvider tabs;
  auto host_owned = std::make_unique<HudOverlayHostAdapter>();
  auto *host = host_owned.get();
  MapPanel panel(std::move(host_owned));
  panel.setViewSettings(fx.viewSettings);
  panel.setEditorSession(fx.session());
  panel.setCurrentFloor(7);
  panel.setZoom(1.0f);
  panel.centerOnTile(Position{20, 20, 7});
  AppLogic::HotkeyController ctrl(reg, fx.viewSettings, &panel, ingame_box, tabs);
  Rendering::RenderState state;
  Rendering::MapRenderer renderer(&fx.cd, nullptr);

  auto stepBoth = [&]() {
    TestHarness::runImGuiFrame([&]() {
      ctrl.processImGuiInput(true);
      ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
      ImGui::SetNextWindowSize(ImVec2(1280.0f, 800.0f));
      ImGui::Begin("HudClickHost", nullptr, ImGuiWindowFlags_NoDecoration);
      panel.render(map, state, &renderer);
      ImGui::End();
    });
  };
  auto clickRectCenter = [&](const TooltipRectF &r) {
    ImGui::GetIO().AddMousePosEvent(r.x + r.w * 0.5f, r.y + r.h * 0.5f);
    stepBoth();
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    stepBoth();
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    stepBoth();
  };

  // Hold Y past 180ms to open interactive Hold-Y HUD.
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, true);
  for (int i = 0; i < 6; ++i) {
    stepBoth();
  }
  check(host->hud_state.visible && host->overlay.getLastHudLayout().visible,
        "Holding Y >= 180ms must open interactive Hold-Y HUD");

  const MapCardHudLayout lay = host->overlay.getLastHudLayout();
  check(lay.master_pill_rect.w > 0.0f && lay.enable_all_rect.w > 0.0f &&
            lay.disable_all_rect.w > 0.0f && !lay.row_rects.empty(),
        "Interactive HUD layout must populate master/all/row hit rects");

  // 1. Click [Y: ON] -> OFF -> ON (master_pill_rect width must stay stable across toggle).
  clickRectCenter(lay.master_pill_rect);
  check(!fx.viewSettings.show_tooltips,
        "Clicking [Y: ON] in Hold-Y HUD must turn Master Switch OFF");
  check(std::holds_alternative<std::monostate>(panel.takePendingCardAction()),
        "Clicking HUD must block underlying map/card actions");
  const MapCardHudLayout lay_off = host->overlay.getLastHudLayout();
  check(std::abs(lay_off.master_pill_rect.x - lay.master_pill_rect.x) < 0.5f &&
            std::abs(lay_off.master_pill_rect.w - lay.master_pill_rect.w) < 0.5f,
        "master_pill_rect must stay width-stable across [Y: ON] <-> [Y: OFF]");
  clickRectCenter(lay_off.master_pill_rect);
  if (!fx.viewSettings.show_tooltips) {
    const auto hit = lay_off.hitTest({lay_off.master_pill_rect.x + lay_off.master_pill_rect.w * 0.5f,
                                      lay_off.master_pill_rect.y + lay_off.master_pill_rect.h * 0.5f});
    throw std::runtime_error(
        "Clicking [Y: OFF] in Hold-Y HUD must turn Master Switch ON (hud_vis=" +
        std::to_string(host->hud_state.visible) +
        " lay_vis=" + std::to_string(host->overlay.getLastHudLayout().visible) +
        " hov=" + std::to_string(panel.isViewportHovered()) +
        " hit=" + std::to_string(static_cast<int>(hit.kind)) +
        " px=" + std::to_string(lay_off.master_pill_rect.x) +
        " pw=" + std::to_string(lay_off.master_pill_rect.w) + ")");
  }

  // 2. Click [All OFF] -> all slots disabled, then [Y+3] Teleports -> enabled (slot 3 ON).
  clickRectCenter(lay.disable_all_rect);
  check(!fx.viewSettings.map_card_filters.anyEnabledInRange(1u, 10u),
        "Clicking [All OFF] must disable all builtin slots");
  TooltipRectF tp_row{};
  for (const auto &rr : lay.row_rects) {
    if (rr.slot == BuiltinMapCardSlots::kTeleports) {
      tp_row = rr.rect;
      break;
    }
  }
  check(tp_row.w > 0.0f, "Teleports row rect missing from Hold-Y HUD");
  clickRectCenter(tp_row);
  check(fx.viewSettings.map_card_filters.isSlotEnabled(
            BuiltinMapCardSlots::kTeleports) &&
            fx.viewSettings.show_tooltips,
        "Clicking [Y+3] Teleports row must toggle slot 3 ON");

  // 3. Releasing Y after holding & clicking HUD must NOT toggle Master Switch and must close HUD.
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, false);
  stepBoth();
  check(fx.viewSettings.show_tooltips && !host->hud_state.visible,
        "Releasing held Y after clicking HUD must close HUD without toggling Master Switch");
}

inline void testExpandedDeckOverridesSouthNeighborCardHitTest() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(800.0f, 800.0f));
  initHeadlessFonts();

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  const Position deck_pos{18, 18, 7};
  const Position south_pos{18, 19, 7};
  (void)map.upsertWaypoint("WpA", deck_pos);
  (void)map.upsertWaypoint("WpB", deck_pos);
  (void)map.upsertWaypoint("WpC", deck_pos);
  (void)map.upsertWaypoint("WpD", deck_pos);
  (void)map.upsertWaypoint("WpSouth", south_pos);

  MapViewCamera cam;
  cam.setViewport({0.0f, 0.0f}, {800.0f, 800.0f});
  cam.setZoom(1.0f);
  cam.centerOnTile(deck_pos);

  ViewSettings vs;
  vs.show_tooltips = true;
  MapCardOverlay overlay;

  auto step = [&](glm::vec2 mp) {
    TestHarness::runImGuiFrame([&]() {
      overlay.render(MapCardRenderParams{
          .draw_list = ImGui::GetBackgroundDrawList(),
          .camera = &cam,
          .map = &map,
          .view_settings = &vs,
          .mouse_pos = mp,
          .canvas_hovered = true,
          .ui_animation_mode = UiAnimationMode::Off,
          .now_seconds = 1.0,
      });
    });
  };

  step({0.0f, 0.0f});
  const float cx = cam.tileToScreen(deck_pos).x + 16.0f;
  const float deck_front_bottom = cam.tileToScreen(deck_pos).y - 8.0f;
  // Expand the 4-card deck at (18,18,7) using a point high on its peeking spine.
  step({cx, deck_front_bottom - 90.0f});
  check(overlay.getExpandedDeckAnchor() == std::optional<Position>{deck_pos},
        "4-card deck at (18,18,7) must expand when spine is hovered");

  // Find a vertical point covered by BOTH the expanded deck and the south neighbor card.
  const float overlap_y = deck_front_bottom - 8.0f;
  step({cx, overlap_y});
  const auto hit = overlay.hitTestMapCard({cx, overlap_y});
  check(hit.has_value() && hit->anchor == deck_pos,
        "hitTestMapCard must prioritize expanded deck over occluded south neighbor card");
  check(overlay.getHoveredKey().has_value() &&
            overlay.getHoveredKey()->anchor == deck_pos,
        "updateHoverState must prioritize expanded deck over occluded south neighbor card");
}

inline void testUnboundShowTooltipsDoesNotHijackY() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));
  initHeadlessFonts();

  HotkeyRegistry empty_reg;
  ViewSettings vs;
  IngameBoxWindow ingame_box;
  EmptyTabProvider tabs;
  auto host = std::make_unique<MapCardInteractionCases::OverlayHostAdapter>();
  MapPanel panel(std::move(host));
  AppLogic::HotkeyController ctrl(empty_reg, vs, &panel, ingame_box, tabs);

  auto stepKeys = [&]() {
    TestHarness::runImGuiFrame([&]() { ctrl.processImGuiInput(true); });
  };

  // Unbound SHOW_TOOLTIPS must NOT hijack Y or Y+3 chords.
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, true);
  stepKeys();
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, false);
  stepKeys();
  check(vs.show_tooltips, "Unbound SHOW_TOOLTIPS must not toggle on Y tap");

  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, true);
  stepKeys();
  ImGui::GetIO().AddKeyEvent(ImGuiKey_3, true);
  stepKeys();
  ImGui::GetIO().AddKeyEvent(ImGuiKey_3, false);
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Y, false);
  stepKeys();
  check(vs.show_tooltips &&
            vs.map_card_filters.isSlotEnabled(BuiltinMapCardSlots::kTeleports),
        "Unbound SHOW_TOOLTIPS must not hijack Y+3 chord");
}

inline void runAll() {
  testCompactHeaderAndHoldYHud();
  testAccordionDeckStackHysteresisAndActions();
  testHotkeyControllerMapCardChords();
  testHoldYHudClicksAndNoMasterToggleOnRelease();
  testExpandedDeckOverridesSouthNeighborCardHitTest();
  testUnboundShowTooltipsDoesNotHijackY();
}

} // namespace MapCardDeckAndChordCases
