#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MenuBarDefinition.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseFieldController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Presentation/MenuBar.h"
#include "Presentation/Overlays/Cards/MapCardOverlay.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Tooltips/Providers/TileAttributeCardProvider.h"
#include "Services/Tooltips/Providers/WaypointCardProvider.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Properties/BrowseFieldDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Map/IMapOverlayHost.h"
#include "UI/Map/MapCardContextMenu.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"

#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

namespace MapCardInteractionCases {

using namespace MapEditor;
using namespace MapEditor::Core::Tooltips;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::Services::Tooltips;
using namespace MapEditor::UI;

inline void check(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

class OverlayHostAdapter final : public IMapOverlayHost {
public:
  MapCardOverlay overlay;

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
  void setPinnedMapCard(std::optional<uint64_t> card_token) noexcept override {
    overlay.setPinnedMapCard(card_token);
  }
  void renderSelectionOverlays(const SelectionOverlayRequest &) override {}
  void renderWorldOverlays(const WorldOverlayRequest &req) override {
    overlay.render(MapCardRenderParams{
        .draw_list = req.drawList,
        .camera = req.camera,
        .map = req.map,
        .client_data = req.clientData,
        .sprite_manager = req.spriteManager,
        .view_settings = req.viewSettings,
        .anim_ticks = req.animTicks,
        .tile_overrides = req.tileOverrides,
        .active_house_id = req.activeHouseId,
        .active_zone_id = req.activeZoneId,
        .is_zone_brush_active = req.isZoneBrushActive,
        .mouse_pos = req.mousePos,
        .canvas_hovered = req.canvasHovered,
        .ui_animation_mode = UiAnimationMode::Off,
        .now_seconds = 10.0,
    });
  }
  void renderPreviewOverlay(const PreviewOverlayRequest &) override {}
  void renderCursorBadge(const CursorBadgeRequest &) override {}
  void renderTeleportPickOverlay(const TeleportPickOverlayRequest &) override {}
  void renderStatusOverlay(const StatusOverlayRequest &) override {}
};

template <typename TileToScreenFn>
[[nodiscard]] inline glm::vec2 findCardPoint(
    const MapCardOverlay &overlay, TileToScreenFn &&tile_to_screen, float zoom,
    const Position &anchor, std::string_view provider_id,
    uint64_t expected_instance_id = 0u) {
  const glm::vec2 ts = tile_to_screen(anchor);
  const float cx = ts.x + 16.0f * zoom;
  for (float dy = 12.0f; dy <= 520.0f; dy += 8.0f) {
    const glm::vec2 p{cx, ts.y - dy};
    if (const auto hit = overlay.hitTestMapCard(p)) {
      if (hit->anchor == anchor && hit->provider_id == provider_id &&
          (expected_instance_id == 0u ||
           hit->interaction.properties_target.instance_id ==
               expected_instance_id)) {
        return p;
      }
    }
  }
  throw std::runtime_error("Failed to locate rendered card hit rect");
}

inline void configureInteractionCatalog(ClientDataService &cd) {
  ItemType grass;
  grass.server_id = grass.client_id = 100;
  grass.group = ItemGroup::Ground;
  grass.name = "grass";

  ItemType marble;
  marble.server_id = marble.client_id = 410;
  marble.group = ItemGroup::Ground;
  marble.name = "black marble floor";

  ItemType book;
  book.server_id = book.client_id = 2821;
  book.name = "book";
  book.flags = ItemFlag::CanWriteText | ItemFlag::CanReadText;
  book.maxTextLen = 1023;

  ItemType tp;
  tp.server_id = tp.client_id = 1949;
  tp.name = "magic forcefield";
  tp.group = ItemGroup::Teleport;
  tp.item_type = ItemTypeEnum::Teleport;

  ItemType coin;
  coin.server_id = coin.client_id = 3031;
  coin.name = "gold coin";
  coin.flags = ItemFlag::Stackable;

  cd.setItems({grass, marble, book, tp, coin});
}

inline void testHitTestAndPinLifecycle() {
  ClientDataService cd;
  configureInteractionCatalog(cd);

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  const Position pos{10, 10, 7};
  check(map.upsertWaypoint("WpA", pos), "upsert WpA failed");
  auto *tile = map.getOrCreateTile(pos);
  auto g = std::make_unique<Item>(410);
  g->setType(cd.getItemTypeByServerId(410));
  tile->setGround(std::move(g));

  auto book = std::make_unique<Item>(2821);
  book->setType(cd.getItemTypeByServerId(2821));
  book->setText("Mid-stack lore");
  tile->addItem(std::move(book));
  const uint64_t book_id = tile->getItems()[0]->getInstanceId();

  auto tp = std::make_unique<Item>(1949);
  tp->setType(cd.getItemTypeByServerId(1949));
  tp->setTeleportDestination(Position{20, 20, 7});
  tile->addItem(std::move(tp));
  const uint64_t tp_id = tile->getItems()[1]->getInstanceId();

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 900.0f));
  ImGui::GetIO().FontDefault = ImGui::GetIO().Fonts->AddFontDefault();
  unsigned char *px = nullptr;
  int fw = 0, fh = 0;
  ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&px, &fw, &fh);
  Typography::setBaseSize(15.0f);

  MapViewCamera camera;
  camera.setViewport({0.0f, 0.0f}, {1280.0f, 900.0f});
  camera.setZoom(1.0f);
  camera.centerOnTile(pos);

  ViewSettings vs;
  vs.show_tooltips = true;
  vs.show_waypoints = true;

  MapCardOverlay overlay;
  auto renderFrame = [&](glm::vec2 mp, bool hovered) {
    TestHarness::runImGuiFrame([&]() {
      overlay.render(MapCardRenderParams{
          .draw_list = ImGui::GetBackgroundDrawList(),
          .camera = &camera,
          .map = &map,
          .client_data = &cd,
          .view_settings = &vs,
          .mouse_pos = mp,
          .canvas_hovered = hovered,
          .ui_animation_mode = UiAnimationMode::Off,
          .now_seconds = 1.0,
      });
    });
  };

  renderFrame({0.0f, 0.0f}, true);
  check(overlay.getLastVisibleCardCount() == 3u,
        "Expected 3 stacked cards (WpA + book + teleport)");

  auto t2s = [&](const Position &p) { return camera.tileToScreen(p); };
  const glm::vec2 tp_pt = findCardPoint(
      overlay, t2s, 1.0f, pos, TileAttributeCardProvider::kProviderId, tp_id);
  const auto tp_hit = overlay.hitTestMapCard(tp_pt);
  check(tp_hit.has_value() &&
            tp_hit->interaction.properties_target.instance_id == tp_id,
        "hitTestMapCard must resolve exact front teleport instance_id in collapsed deck");

  // Hover front card to expand the 3-card Accordion Deck Stack, then resolve mid-fan cards.
  renderFrame(tp_pt, true);
  check(overlay.getExpandedDeckAnchor() == std::optional<Position>{pos},
        "Hovering 3-card deck must expand Accordion fan");

  const glm::vec2 wp_pt =
      findCardPoint(overlay, t2s, 1.0f, pos, WaypointCardProvider::kProviderId);
  const glm::vec2 book_pt = findCardPoint(
      overlay, t2s, 1.0f, pos, TileAttributeCardProvider::kProviderId, book_id);

  check(camera.screenToTile(book_pt).y < pos.y,
        "Mid-stack book card should float above neighbor tile");
  const auto book_hit = overlay.hitTestMapCard(book_pt);
  check(book_hit.has_value() && book_hit->card_token != 0u &&
            book_hit->interaction.properties_target.instance_id == book_id,
        "hitTestMapCard must resolve exact mid-stack book instance_id");

  // Hovering book pops it to front; pinned token holds popped state while popup open.
  renderFrame(book_pt, true);
  check(overlay.getHoveredKey().has_value() &&
            overlay.getHoverProgress() == 1.0f,
        "Hovered book card must pop to front with instant UiAnimationMode::Off");
  overlay.setPinnedMapCard(book_hit->card_token);
  renderFrame({0.0f, 0.0f}, false);
  check(overlay.getPinnedMapCard() == book_hit->card_token &&
            overlay.getHoverProgress() == 1.0f,
        "Pinned card must stay popped while popup is open (canvas_hovered=false)");
  // Lifted rect still hit-tests back to pinned card.
  const auto lifted_hit = overlay.hitTestMapCard({book_pt.x, book_pt.y - 3.0f});
  check(lifted_hit.has_value() &&
            lifted_hit->card_token == book_hit->card_token,
        "hitTestMapCard must check topmost pinned card's lifted rect first");
  overlay.setPinnedMapCard(std::nullopt);

  // Hidden / minimap / LOD / clearCache must all return nullopt.
  vs.show_as_minimap = true;
  renderFrame(tp_pt, true);
  check(!overlay.hitTestMapCard(tp_pt).has_value(),
        "show_as_minimap must clear hitTestMapCard results");
  vs.show_as_minimap = false;

  overlay.setLODMode(true);
  renderFrame(tp_pt, true);
  check(!overlay.hitTestMapCard(tp_pt).has_value(),
        "LOD mode must clear hitTestMapCard results");
  overlay.setLODMode(false);

  camera.setZoom(0.15f);
  renderFrame(tp_pt, true);
  check(!overlay.hitTestMapCard(tp_pt).has_value(),
        "zoom < 0.20f must clear hitTestMapCard results");
  camera.setZoom(1.0f);

  renderFrame(tp_pt, true);
  check(overlay.hitTestMapCard(tp_pt).has_value(), "Expected valid hit before clear");
  overlay.clearCache();
  check(!overlay.hitTestMapCard(tp_pt).has_value(),
        "clearCache must clear visible cards so hitTestMapCard returns nullopt");
}

template <typename StepFn>
[[nodiscard]] inline MapContextAction clickPopupMenuItem(
    StepFn &&step, const char *leaf_label, MapContextAction &last_action) {
  ImGuiWindow *popup = PropertiesUiTestSupport::activePopupWindow();
  check(popup != nullptr, "MapCardContextMenu popup must be open");
  last_action = std::monostate{};
  const ImGuiID id = popup->GetID(leaf_label);
  ImGui::ActivateItemByID(id);
  step();
  return last_action;
}

inline void testMapPanelSingleClickRightClickMenuAndAbaSafety() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 900.0f));
  ImGui::GetIO().FontDefault = ImGui::GetIO().Fonts->AddFontDefault();
  unsigned char *px = nullptr;
  int fw = 0, fh = 0;
  ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&px, &fw, &fh);
  Typography::setBaseSize(15.0f);

  TestHarness::CanvasTestHarness fx;
  configureInteractionCatalog(fx.cd);

  auto *map = fx.map();
  const Position anchor{10, 10, 7};
  check(map->upsertWaypoint("WpA", anchor), "upsert WpA failed");
  auto *tile = map->getOrCreateTile(anchor);
  auto ground = std::make_unique<Item>(410);
  ground->setType(fx.cd.getItemTypeByServerId(410));
  tile->setGround(std::move(ground));

  auto book = std::make_unique<Item>(2821);
  book->setType(fx.cd.getItemTypeByServerId(2821));
  book->setText("Mid-stack secret");
  tile->addItem(std::move(book));
  const uint64_t book_id = tile->getItems()[0]->getInstanceId();

  auto tp = std::make_unique<Item>(1949);
  tp->setType(fx.cd.getItemTypeByServerId(1949));
  tp->setTeleportDestination(Position{20, 20, 7});
  tile->addItem(std::move(tp));
  const uint64_t tp_id = tile->getItems()[1]->getInstanceId();

  auto coin = std::make_unique<Item>(3031, 5);
  coin->setType(fx.cd.getItemTypeByServerId(3031));
  tile->addItem(std::move(coin));

  // Arm active ground brush so any click-through would mutate background tiles.
  check(fx.coord.activateBrush(fx.grass, Core::BrushActivationReason::UserPick) &&
            fx.ctrl.hasBrush(),
        "Expected active ground brush");

  auto host_owned = std::make_unique<OverlayHostAdapter>();
  auto *host = host_owned.get();
  MapPanel panel(std::move(host_owned));
  fx.viewSettings.show_tooltips = true;
  fx.viewSettings.show_waypoints = true;
  panel.setViewSettings(fx.viewSettings);
  panel.setSelectionSettings(&fx.selSettings);
  panel.setBrushController(&fx.ctrl);
  panel.setInputController(&fx.input);
  panel.setModeCoordinator(&fx.coord);
  panel.setEditorSession(fx.session());
  panel.setZoom(1.0f);
  panel.centerOnTile(anchor);

  Rendering::MapRenderer renderer(&fx.cd, nullptr);
  Rendering::RenderState render_state;
  MapCardContextMenu::RenderContext menu_ctx{
      .document = fx.session(),
      .brush_controller = &fx.ctrl,
      .allow_search = true,
  };

  MapContextAction last_menu_action{};
  auto stepPanel = [&]() {
    TestHarness::runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(1280.0f, 900.0f), ImGuiCond_Always);
      if (ImGui::Begin("MapCardInteractionPanel", nullptr,
                       ImGuiWindowFlags_NoDecoration)) {
        panel.render(map, render_state, &renderer);
        last_menu_action = panel.renderCardContextMenu(menu_ctx);
      }
      ImGui::End();
    });
  };

  stepPanel();
  stepPanel();

  auto t2s = [&](const Position &p) { return panel.tileToScreen(p); };
  const glm::vec2 tp_pt = findCardPoint(
      host->overlay, t2s, 1.0f, anchor, TileAttributeCardProvider::kProviderId, tp_id);
  // Expand the 3-card deck first by hovering its planted front teleport card.
  ImGui::GetIO().AddMousePosEvent(tp_pt.x, tp_pt.y);
  stepPanel();
  stepPanel();
  const glm::vec2 wp_pt =
      findCardPoint(host->overlay, t2s, 1.0f, anchor, WaypointCardProvider::kProviderId);
  const glm::vec2 book_pt = findCardPoint(
      host->overlay, t2s, 1.0f, anchor, TileAttributeCardProvider::kProviderId, book_id);

  // 1. Single-clicking floating book card emits OpenPropertiesAction and does NOT paint background tile.
  const Position bg_pos = panel.screenToTile(book_pt);
  check(bg_pos != anchor && map->getTile(bg_pos) == nullptr,
        "Floating book card must sit above an empty neighbor tile");
  ImGui::GetIO().AddMousePosEvent(book_pt.x, book_pt.y);
  stepPanel();
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
  stepPanel();
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
  stepPanel();

  const MapContextAction click_act = panel.takePendingCardAction();
  const auto *open_act = std::get_if<ContextActions::OpenPropertiesAction>(&click_act);
  check(open_act != nullptr && open_act->target.kind == PropertyTargetKind::Item &&
            open_act->target.pos == anchor &&
            open_act->target.instance_id == book_id,
        "Single-clicking mid-stack book card must emit OpenPropertiesAction for book_id");
  check(map->getTile(bg_pos) == nullptr && fx.sel().isEmpty(),
        "Clicking item card must NOT paint or select background tile even with active brush");

  EntityPropertiesWindow props_win;
  EntityPropertiesController props_ctrl;
  BrowseFieldDialog bf_dlg;
  BrowseFieldController bf_ctrl;
  BrowseTileWindow bt_win;
  const MapContextActionDispatcher::Context disp_ctx{
      .document = fx.session(),
      .history = fx.session(),
      .session_id = 1u,
      .client_data = &fx.cd,
      .view_settings = &fx.viewSettings,
      .brush_registry = &fx.reg,
      .browse_tile = &bt_win,
      .entity_properties_controller = &props_ctrl,
      .entity_properties_window = &props_win,
      .browse_field_controller = &bf_ctrl,
      .browse_field_dialog = &bf_dlg,
      .show_notifications = false,
  };
  check(MapContextActionDispatcher::dispatch(click_act, disp_ctx) &&
            props_ctrl.isOpen() &&
            props_ctrl.getTarget().instance_id == book_id,
        "MapContextActionDispatcher must open EntityPropertiesController on mid-stack book");
  props_ctrl.cancel(&props_win);

  // 2. Right-clicking teleport card opens MapCardContextMenu, pins it, and emits typed actions.
  auto rightClickAt = [&](glm::vec2 pt) {
    ImGui::GetIO().AddMousePosEvent(pt.x, pt.y);
    stepPanel();
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
    stepPanel();
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
    stepPanel();
  };

  const auto expected_tp_hit = host->overlay.hitTestMapCard(tp_pt);
  check(expected_tp_hit.has_value(), "Teleport card hit expected");
  rightClickAt(tp_pt);
  check(PropertiesUiTestSupport::activePopupWindow() != nullptr &&
            host->overlay.getPinnedMapCard() == expected_tp_hit->card_token,
        "Right-clicking teleport card must open menu and pin card_token");

  const MapContextAction edit_act =
      clickPopupMenuItem(stepPanel, "Edit Item...", last_menu_action);
  const auto *edit_open = std::get_if<ContextActions::OpenPropertiesAction>(&edit_act);
  check(edit_open != nullptr && edit_open->target.instance_id == tp_id,
        "Clicking Edit Item... must emit OpenPropertiesAction for tp_id");
  check(!host->overlay.getPinnedMapCard().has_value(),
        "Closing MapCardContextMenu must clear pinned card token");

  rightClickAt(tp_pt);
  const MapContextAction goto_act =
      clickPopupMenuItem(stepPanel, "Go To Destination", last_menu_action);
  const auto *goto_pos = std::get_if<ContextActions::GoToPositionAction>(&goto_act);
  check(goto_pos != nullptr && goto_pos->destination == Position{20, 20, 7},
        "Clicking Go To Destination must emit GoToPositionAction(20, 20, 7)");

  rightClickAt(tp_pt);
  const MapContextAction copy_id_act =
      clickPopupMenuItem(stepPanel, "Copy Server ID", last_menu_action);
  const auto *copy_id = std::get_if<ContextActions::CopyTextAction>(&copy_id_act);
  check(copy_id != nullptr && copy_id->text == "1949",
        "Clicking Copy Server ID must emit CopyTextAction('1949')");

  // 3. ABA safety: remove live teleport while menu is open -> render safely with Edit Item disabled.
  rightClickAt(tp_pt);
  (void)map->getTile(anchor)->removeItem(1u);
  stepPanel();
  check(PropertiesUiTestSupport::activePopupWindow() != nullptr,
        "Open menu must survive live item deletion without crashing (ABA-safe)");
  const MapContextAction stale_act =
      clickPopupMenuItem(stepPanel, "Edit Item...", last_menu_action);
  check(std::holds_alternative<std::monostate>(stale_act),
        "Deleted target must disable Edit Item... and emit no action");
  panel.closeCardContextMenu();
  stepPanel();

  // 4. Right-clicking Macro card opens Copy Name / Copy Position; LMB single-click passes through.
  // (Teleport was deleted above, so anchor now holds 2 stacked cards; re-query wp_pt.)
  const glm::vec2 wp_pt_after =
      findCardPoint(host->overlay, t2s, 1.0f, anchor, WaypointCardProvider::kProviderId);
  ImGui::GetIO().AddMousePosEvent(wp_pt_after.x, wp_pt_after.y);
  stepPanel();
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
  stepPanel();
  ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
  stepPanel();
  check(std::holds_alternative<std::monostate>(panel.takePendingCardAction()),
        "Single-clicking Macro Waypoint card must pass LMB through (no card action)");

  rightClickAt(wp_pt_after);
  check(PropertiesUiTestSupport::activePopupWindow() != nullptr,
        "Right-clicking Macro Waypoint card must open MapCardContextMenu");
  const MapContextAction copy_wp_act =
      clickPopupMenuItem(stepPanel, "Copy Name", last_menu_action);
  const auto *copy_wp = std::get_if<ContextActions::CopyTextAction>(&copy_wp_act);
  check(copy_wp != nullptr && copy_wp->text == "WpA",
        "Clicking Copy Name on Waypoint card must emit CopyTextAction('WpA')");
}

inline void testMenuBarMapCardsViewSubmenuAndQuickToggleButton() {
  Services::ViewSettings vs;
  Domain::SelectionSettings sel;
  check(vs.show_tooltips, "ViewSettings::show_tooltips must default to true");

  Presentation::MenuBar menu_bar(vs, sel, nullptr, nullptr);
  Domain::MenuBarDefinition def;
  Domain::TopLevelMenu view_menu;
  view_menu.name = "View";
  view_menu.items.push_back(Domain::MenuEntry{
      .kind = Domain::MenuItemKind::Action,
      .name = "Show tooltips",
      .action = "SHOW_TOOLTIPS",
      .hotkey = "Y",
  });
  view_menu.items.push_back(Domain::MenuEntry{
      .kind = Domain::MenuItemKind::Special,
      .name = "Map Cards (imgui)",
      .special = "MAP_CARDS",
  });
  def.menus.push_back(std::move(view_menu));
  menu_bar.setDefinition(std::move(def));

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().FontDefault = ImGui::GetIO().Fonts->AddFontDefault();
  unsigned char *px = nullptr;
  int fw = 0, fh = 0;
  ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&px, &fw, &fh);
  Typography::setBaseSize(15.0f);

  auto renderBar = [&]() {
    TestHarness::runImGuiFrame([&]() {
      if (ImGui::BeginMainMenuBar()) {
        menu_bar.render(false);
        ImGui::EndMainMenuBar();
      }
    });
  };

  renderBar();
  renderBar();

  ImGuiWindow *bar_win = ImGui::FindWindowByName("##MainMenuBar");
  check(bar_win != nullptr, "MainMenuBar window must exist after render");
  // BeginMenuBar() pushes "##MenuBar" onto the window's ID stack.
  const ImGuiID menubar_seed = bar_win->GetID("##MenuBar");
  const ImGuiID toggle_id =
      ImHashStr("###MenuBarMapCardsToggle", 0, menubar_seed);
  check(toggle_id != 0u, "MenuBar Y quick-toggle button ID must be non-zero");

  ImGui::ActivateItemByID(toggle_id);
  renderBar();
  check(!vs.show_tooltips,
        "Clicking MenuBar Y toggle must flip show_tooltips true -> false");

  ImGui::ActivateItemByID(toggle_id);
  renderBar();
  check(vs.show_tooltips,
        "Clicking MenuBar Y toggle must flip show_tooltips false -> true");

  // BeginMenu(label) hashes "" under PushID(label) (matching ModalLayoutAndTooltipTests).
  auto beginMenuId = [](ImGuiID parent_seed, const char *label) noexcept {
    return ImHashStr("", 0, ImHashStr(label, 0, parent_seed));
  };
  const int view_idx = 0;
  const ImGuiID view_scope =
      ImHashData(&view_idx, sizeof(view_idx), menubar_seed);
  ImGui::ActivateItemByID(beginMenuId(view_scope, "View"));
  renderBar();

  ImGuiWindow *view_popup = PropertiesUiTestSupport::activePopupWindow();
  check(view_popup != nullptr, "View menu popup must open");
  const ImGuiID map_cards_scope = view_popup->GetID(1);
  ImGui::ActivateItemByID(beginMenuId(map_cards_scope, "Map Cards (imgui)"));
  renderBar();
  renderBar();

  ImGuiWindow *cards_popup = PropertiesUiTestSupport::activePopupWindow();
  check(cards_popup != nullptr && cards_popup != view_popup,
        "Map Cards (imgui) submenu must open");

  const ImGuiID tp_scope =
      cards_popup->GetID(static_cast<int>(BuiltinMapCardSlots::kTeleports));
  const ImGuiID tp_item = ImHashStr("Teleports", 0, tp_scope);
  ImGui::ActivateItemByID(tp_item);
  renderBar();
  check(!vs.map_card_filters.isSlotEnabled(BuiltinMapCardSlots::kTeleports),
        "Clicking Teleports in View -> Map Cards (imgui) must disable slot 3");
  check(PropertiesUiTestSupport::activePopupWindow() == cards_popup,
        "Toggling category in Map Cards submenu must keep menu open");

  ImGui::ActivateItemByID(cards_popup->GetID("Disable All Categories"));
  renderBar();
  check(!vs.map_card_filters.anyEnabledInRange(1u, 10u),
        "Disable All Categories must disable all slots");

  ImGui::ActivateItemByID(cards_popup->GetID("Enable All Categories"));
  renderBar();
  check(vs.map_card_filters.isSlotEnabled(BuiltinMapCardSlots::kTeleports) &&
            vs.show_tooltips,
        "Enable All Categories must re-enable slots and Master Switch");
}

inline void runAll() {
  testHitTestAndPinLifecycle();
  testMapPanelSingleClickRightClickMenuAndAbaSafety();
}

} // namespace MapCardInteractionCases
