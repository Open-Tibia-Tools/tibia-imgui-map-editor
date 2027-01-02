#include "Core/Tooltips/TooltipCardModel.h"
#include "Core/Tooltips/TooltipTextWrap.h"
#include "Domain/ChunkedMap.h"
#include "Domain/HotkeyActionIds.h"
#include "Domain/House.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/ZoneOverlayPrimitive.h"
#include "Presentation/Overlays/Cards/MapCardOverlay.h"
#include "Presentation/Overlays/ZoneOverlay.h"
#include "Services/ClientDataService.h"
#include "Services/ViewOverlayActionTable.h"
#include "Services/ViewSettings.h"
#include "Tests/MapCardDeckAndChordCases.h"
#include "Tests/MapCardInteractionCases.h"
#include "Tests/TestEntry.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/BrushTooltipLayout.h"
#include "UI/Map/MapViewCamera.h"
#include "UI/Widgets/PaletteTooltipPainter.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Core::Tooltips;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Tooltips;
using namespace MapEditor::UI;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

bool near(float a, float b, float eps = 0.5f) noexcept {
  return std::abs(a - b) <= eps;
}

float srgbToLinear(uint8_t c) noexcept {
  const float s = static_cast<float>(c) / 255.0f;
  return (s <= 0.04045f) ? (s / 12.92f) : std::pow((s + 0.055f) / 1.055f, 2.4f);
}

float relativeLuminance(ImU32 col) noexcept {
  const uint8_t r = static_cast<uint8_t>((col >> IM_COL32_R_SHIFT) & 0xFFu);
  const uint8_t g = static_cast<uint8_t>((col >> IM_COL32_G_SHIFT) & 0xFFu);
  const uint8_t b = static_cast<uint8_t>((col >> IM_COL32_B_SHIFT) & 0xFFu);
  return 0.2126f * srgbToLinear(r) + 0.7152f * srgbToLinear(g) +
         0.0722f * srgbToLinear(b);
}

float wcagContrast(ImU32 fg, ImU32 bg) noexcept {
  const float l1 = relativeLuminance(fg);
  const float l2 = relativeLuminance(bg);
  const float hi = std::max(l1, l2);
  const float lo = std::min(l1, l2);
  return (hi + 0.05f) / (lo + 0.05f);
}

float fixedMeasure(TooltipTextRole role, std::string_view text) {
  return static_cast<float>(text.size()) *
         ((role == TooltipTextRole::Title) ? 8.0f : 6.5f);
}

class SingleTileOverride final : public ITileOverrideProvider {
public:
  explicit SingleTileOverride(Position pos) : pos_(pos) {}
  [[nodiscard]] bool hasOverridesInChunk(int32_t cx, int32_t cy,
                                         int16_t fz) const noexcept override {
    return fz == pos_.z && cx == (pos_.x >> 5) && cy == (pos_.y >> 5);
  }
  [[nodiscard]] const Tile *findOverrideTile(int32_t, int32_t,
                                             int16_t) const noexcept override {
    return nullptr;
  }
  [[nodiscard]] TileOverrideView resolveOverride(int32_t x, int32_t y,
                                                 int16_t z) const noexcept override {
    if (x == pos_.x && y == pos_.y && z == pos_.z) {
      return TileOverrideView{.kind = TileOverrideKind::Delete};
    }
    return {};
  }

private:
  Position pos_;
};

void testAccentDistinctnessAndWcagContrast() {
  constexpr std::array<TooltipCardAccent, 9> kMapAccents{{
      TooltipCardAccent::Item,
      TooltipCardAccent::Text,
      TooltipCardAccent::Teleport,
      TooltipCardAccent::Door,
      TooltipCardAccent::Depot,
      TooltipCardAccent::Waypoint,
      TooltipCardAccent::TownTemple,
      TooltipCardAccent::House,
      TooltipCardAccent::Zone,
  }};

  for (const bool light : {false, true}) {
    std::set<ImU32> unique_borders;
    for (const auto acc : kMapAccents) {
      unique_borders.insert(getTooltipAccentColor(acc, light));
    }
    require(unique_borders.size() == kMapAccents.size(),
            "All 9 map-card border accents must be pairwise distinct in Dark & Light themes");

    const TooltipPaintPalette p = resolveTooltipPaintPalette(light);
    const std::array<std::pair<const char *, ImU32>, 6> fg_on_card{{
        {"actionIdText", p.actionIdText},
        {"uniqueIdText", p.uniqueIdText},
        {"doorIdText", p.doorIdText},
        {"depotIdText", p.depotIdText},
        {"teleportText", p.teleportText},
        {"waypointText", p.waypointText},
    }};
    for (const auto &[name, col] : fg_on_card) {
      const float cr = wcagContrast(col, p.windowBg);
      require(cr >= 4.5f,
              std::string(name) + " failed WCAG AA >= 4.5:1 (got " +
                  std::to_string(cr) + ")");
    }
    const float read_cr = wcagContrast(p.readableText, p.textWellBg);
    require(read_cr >= 4.5f,
            "readableText vs textWellBg failed WCAG AA >= 4.5:1 (got " +
                std::to_string(read_cr) + ")");
  }
}

void testVerticalLayoutTextWellContainerAndDpi() {
  TooltipCardData card;
  card.title = "Loot Bag";
  card.subtitle = "Item | #11698";
  card.accent = TooltipCardAccent::Text;
  card.twoColumn = false;

  std::string long_desc;
  std::string long_text;
  for (int i = 1; i <= 15; ++i) {
    if (i > 1) {
      long_desc.push_back('\n');
      long_text.push_back('\n');
    }
    long_desc += "Desc line " + std::to_string(i);
    long_text += "Book line " + std::to_string(i);
  }
  card.leftFields.push_back(TooltipField{
      .label = "Notes",
      .value = long_desc,
      .tone = TooltipFieldTone::Body,
      .wrap = true,
      .maxWrapLines = 8u,
  });
  card.readableText = long_text;
  card.maxReadableTextLines = 12u;

  TooltipSpatialGrid grid;
  grid.title = "Contents (38/60)";
  grid.cols = 5;
  grid.rows = 7;
  for (int i = 0; i < 32; ++i) {
    grid.slots.push_back(TooltipTileSlot{
        .itemId = 3031u,
        .subtype = static_cast<uint16_t>(100),
        .stackCount = static_cast<uint16_t>(100),
    });
  }
  grid.slots.push_back(TooltipTileSlot{
      .overflowCount = 28u,
      .overflowStyle = TooltipOverflowStyle::PrefixPlus,
  });
  card.spatialGrids.push_back(grid);

  const TooltipLayoutOptions opts_1x{
      .tileSize = 32.0f,
      .textMetrics = TooltipTextMetrics{18.0f, 16.0f},
      .minCardWidth = 160.0f,
      .maxCardWidth = 180.0f, // Intentionally narrow to verify 5-col grid expansion
      .stackSectionsVertically = true,
  };
  const auto lay1 = computeTooltipCardLayout(card, fixedMeasure, 1.0f, opts_1x);
  require(lay1.textWellRect.has_value(), "Text well rect must exist");
  require(lay1.readableTextTruncated && lay1.readableTextLines.size() == 13u &&
              lay1.readableTextLines.back() == kTruncationMarker,
          "15-line readableText must cap at 12 content lines + [...] marker");
  require(lay1.leftFields.size() == 1u &&
              lay1.leftFields[0].wrappedLines.size() == 9u &&
              lay1.leftFields[0].wrappedLines.back() == kTruncationMarker,
          "15-line Notes must cap at 8 content lines + [...] marker");
  require(lay1.rightSections.size() == 1u &&
              lay1.rightSections[0].dividerY.has_value() &&
              lay1.rightSections[0].slots.size() == 33u,
          "5-col container grid must stack vertically with divider and 33 slots");
  require(lay1.width > opts_1x.maxCardWidth,
          "Card width must expand to fit 5-column container grid");

  // DPI 2.0f invariant: chrome doubles, supplied textMetrics.smallLineHeight
  // (16.0f) is NOT double-scaled (only the 2.0f inter-line padding scales:
  // 1x = 16 + 2 = 18, 2x = 16 + 4 = 20, NOT 36).
  const TooltipLayoutOptions opts_2x{
      .tileSize = 32.0f,
      .textMetrics = TooltipTextMetrics{18.0f, 16.0f},
      .minCardWidth = 160.0f * 2.0f,
      .maxCardWidth = 180.0f * 2.0f,
      .stackSectionsVertically = true,
  };
  const auto lay2 = computeTooltipCardLayout(card, fixedMeasure, 2.0f, opts_2x);
  require(near(lay2.padding, lay1.padding * 2.0f),
          "dpiScale=2.0f must double chrome padding");
  require(near(lay2.headerSlot.w, lay1.headerSlot.w * 2.0f),
          "dpiScale=2.0f must double header slot chrome");
  require(near(lay1.textWellLineAdvance, 18.0f) &&
              near(lay2.textWellLineAdvance, 20.0f),
          "dpiScale=2.0f must NOT double-scale supplied textMetrics.smallLineHeight");
}

void testWorldSpaceCullingLightAccentAndHoverPopToFront() {
  const TooltipRectF viewport{0.0f, 0.0f, 400.0f, 300.0f};
  require(isTooltipAnchorInCullBounds(-270.0f, 150.0f, viewport, 1.0f),
          "Anchor inside 280px horizontal cull margin must pass");
  require(!isTooltipAnchorInCullBounds(-290.0f, 150.0f, viewport, 1.0f),
          "Anchor outside 280px horizontal cull margin must cull");
  require(isTooltipAnchorInCullBounds(-540.0f, 150.0f, viewport, 2.0f),
          "2x DPI must double horizontal cull margin to 560px");
  require(doesTooltipRectIntersectViewport({-20.0f, 10.0f, 50.0f, 50.0f}, viewport),
          "Partially overlapping card rect must pass viewport intersection check");
  require(!doesTooltipRectIntersectViewport({500.0f, 10.0f, 50.0f, 50.0f}, viewport),
          "Disjoint card rect must fail intersection check");

  // World-space non-clamping + hover pop-to-front + hysteresis + cubic ease-out lift.
  ChunkedMap map;
  map.createNew(128, 128, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  require(map.upsertWaypoint("LowerWp", Position{10, 10, 7}), "upsert LowerWp failed");
  require(map.upsertWaypoint("UpperWp", Position{10, 10, 7}), "upsert UpperWp failed");

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().FontDefault = ImGui::GetIO().Fonts->AddFontDefault();
  unsigned char *px = nullptr;
  int fw = 0, fh = 0;
  ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&px, &fw, &fh);
  Typography::setBaseSize(15.0f);

  MapViewCamera camera;
  camera.setViewport({0.0f, 0.0f}, {1280.0f, 800.0f});
  camera.setZoom(1.0f);
  camera.centerOnTile(Position{10, 10, 7});

  ViewSettings vs;
  vs.show_tooltips = true;
  vs.map_card_filters.setAll(false);
  vs.map_card_filters.setSlotEnabled(BuiltinMapCardSlots::kWaypoints, true);
  vs.show_houses = false;
  vs.show_zones = false;
  vs.show_towns = false;
  vs.show_waypoints = true;

  MapCardOverlay overlay;

  // Compute exact lower card (sub_index=0) base origin matching MapCardOverlay math.
  const glm::vec2 tile_s = camera.tileToScreen(Position{10, 10, 7});
  const float anchor_cx = tile_s.x + 16.0f;
  const float tile_top_y = tile_s.y;

  TooltipCardData lower_probe;
  lower_probe.title = "LowerWp";
  lower_probe.accent = TooltipCardAccent::Waypoint;
  lower_probe.headerBadge = TooltipHeaderBadge::Waypoint;
  lower_probe.leftFields.push_back(TooltipField{
      .label = "Position", .value = "10, 10, 7", .tone = TooltipFieldTone::Waypoint});
  TooltipCardLayout lower_lay{};
  TestHarness::runImGuiFrame([&]() {
    lower_lay = computeTooltipCardLayout(
        lower_probe, measureTooltipTextImGui, 1.0f,
        {.tileSize = 32.0f,
         .textMetrics = queryTooltipTextMetricsImGui(),
         .minCardWidth = 160.0f,
         .maxCardWidth = 260.0f,
         .stackSectionsVertically = true,
         .compactHeader = true});
  });
  const float lower_ox = std::floor(anchor_cx - lower_lay.width * 0.5f);
  const float lower_oy = std::floor((tile_top_y - 8.0f) - lower_lay.height);
  const glm::vec2 lower_center{lower_ox + lower_lay.width * 0.5f,
                               lower_oy + lower_lay.height * 0.5f};

  // Both stacked cards visible, unhovered initially.
  int vtx_unhovered = 0;
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    overlay.render(MapCardRenderParams{
        .draw_list = dl,
        .camera = &camera,
        .map = &map,
        .view_settings = &vs,
        .mouse_pos = {0.0f, 0.0f},
        .canvas_hovered = true,
        .ui_animation_mode = UiAnimationMode::OnHover,
        .now_seconds = 0.0,
    });
    vtx_unhovered = dl->VtxBuffer.Size;
  });
  require(overlay.getLastVisibleCardCount() == 2u &&
              !overlay.getHoveredKey().has_value() &&
              near(overlay.getHoverProgress(), 0.0f, 0.001f),
          "Expected 2 visible stacked cards with no hover initially");

  // Hover lower card -> t=0.0 -> 0.06 (ease 0.875) -> 0.12 (ease 1.0)
  int vtx_hovered = 0;
  auto stepHover = [&](double now_sec, glm::vec2 mp, bool canvas_hov,
                       UiAnimationMode mode = UiAnimationMode::OnHover) {
    TestHarness::runImGuiFrame([&]() {
      ImDrawList *dl = ImGui::GetBackgroundDrawList();
      overlay.render(MapCardRenderParams{
          .draw_list = dl,
          .camera = &camera,
          .map = &map,
          .view_settings = &vs,
          .mouse_pos = mp,
          .canvas_hovered = canvas_hov,
          .ui_animation_mode = mode,
          .now_seconds = now_sec,
      });
      vtx_hovered = dl->VtxBuffer.Size;
    });
  };
  stepHover(1.00, lower_center, true);
  require(overlay.getHoveredKey().has_value() &&
              overlay.getHoveredKey()->sub_index_on_tile == 0u &&
              near(overlay.getHoverProgress(), 0.0f, 0.001f),
          "Hover start must lock lower card key at progress 0.0");

  stepHover(1.06, lower_center, true);
  const float mid = overlay.getHoverProgress();
  require(mid > 0.80f && mid < 0.95f,
          "Mid-animation (60/120ms) cubic ease-out must be ~0.875");

  stepHover(1.12, lower_center, true);
  require(near(overlay.getHoverProgress(), 1.0f, 0.001f),
          "At 120ms hoverProgress must reach 1.0");
  require(vtx_hovered > vtx_unhovered,
          "Hovered card must emit elevated multi-pass soft drop shadow vertices");

  // Anti-flicker hysteresis: pointer in lifted region (-3px above base top) keeps hover locked.
  stepHover(1.15, {lower_ox + lower_lay.width * 0.5f, lower_oy - 3.0f}, true);
  require(overlay.getHoveredKey().has_value() &&
              overlay.getHoveredKey()->sub_index_on_tile == 0u,
          "Hover hysteresis must keep card locked inside union(base, lifted) rect");

  // Leaving union rect clears hover state.
  stepHover(1.20, {0.0f, 0.0f}, true);
  require(!overlay.getHoveredKey().has_value() &&
              near(overlay.getHoverProgress(), 0.0f, 0.001f),
          "Moving outside union rect must clear hover");

  // UiAnimationMode::Off snaps instantly to 1.0f.
  stepHover(2.00, lower_center, true, UiAnimationMode::Off);
  require(overlay.getHoveredKey().has_value() &&
              near(overlay.getHoverProgress(), 1.0f, 0.001f),
          "UiAnimationMode::Off must snap hoverProgress to 1.0 instantly");

  // canvas_hovered = false (e.g. popup open) clears hover immediately.
  stepHover(2.05, lower_center, false, UiAnimationMode::Off);
  require(!overlay.getHoveredKey().has_value(),
          "canvas_hovered=false must clear hover state");

  // Non-clamping off-screen test: move camera far away so tile card is completely outside viewport.
  camera.centerOnTile(Position{100, 100, 7});
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    overlay.render(MapCardRenderParams{
        .draw_list = dl,
        .camera = &camera,
        .map = &map,
        .view_settings = &vs,
    });
  });
  require(overlay.getLastVisibleCardCount() == 0u,
          "Off-screen world-space cards must be culled (never clamped into viewport)");

  // Macro zoom (0.25f) yields compact header-only cards (shorter than Item/ContainerGrid height).
  camera.centerOnTile(Position{10, 10, 7});
  camera.setZoom(0.25f);
  TooltipCardData compact_probe = lower_probe;
  compact_probe.leftFields.clear();
  TooltipCardLayout compact_lay{};
  TestHarness::runImGuiFrame([&]() {
    compact_lay = computeTooltipCardLayout(
        compact_probe, measureTooltipTextImGui, 1.0f,
        {.tileSize = 32.0f,
         .textMetrics = queryTooltipTextMetricsImGui(),
         .minCardWidth = 160.0f,
         .maxCardWidth = 260.0f,
         .stackSectionsVertically = true,
         .compactHeader = true});
  });
  require(compact_lay.height < lower_lay.height,
          "Compact Macro header-only card must be shorter than full detail card");

  // Verify Light-theme headerAccentOverride 0.72x darkening renders cleanly without error.
  TooltipCardData zone_card;
  zone_card.title = "Arena";
  zone_card.subtitle = "Zone #1";
  zone_card.accent = TooltipCardAccent::Zone;
  zone_card.headerAccentOverride = TooltipColorSwatch{200u, 150u, 100u};
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const auto lay = computeTooltipCardLayout(
        zone_card, measureTooltipTextImGui, 1.0f,
        {.textMetrics = queryTooltipTextMetricsImGui(),
         .stackSectionsVertically = true});
    renderTooltipLayout(dl, ImVec2(20.0f, 20.0f), zone_card, lay,
                        TooltipPaintContext{.isLightTheme = true, .hoverProgress = 1.0f});
    require(dl->VtxBuffer.Size > 0, "Light-theme darkened override + hover border must render");
  });
}

void testOverlayHarmonizationAndEndToEndRender() {
  // ZoneOverlayPrimitive must NOT carry ZoneClusterLabelPrimitive (3 variants only)
  static_assert(std::variant_size_v<ZoneOverlayPrimitive> == 3u,
                "ZoneOverlayPrimitive must only hold tile/rect/polygon primitives");

  ClientDataService cd;
  ItemType grass;
  grass.server_id = grass.client_id = 106;
  grass.group = ItemGroup::Ground;
  grass.name = "grass";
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
  cd.setItems({grass, coin, bag});

  ChunkedMap map;
  map.createNew(128, 128, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V5,
      .zone_system_id = std::string(ZoneSystems::kCanary),
  });
  map.setZoneStore(std::make_unique<CanaryZoneStore>());
  map.getCanaryZoneStore()->addZone(1, "Arena");
  map.getCanaryZoneStore()->addZoneId(Position{10, 10, 7}, 1);

  auto h = std::make_unique<House>(1);
  h->name = "Oak Cottage";
  h->rent = 15000;
  h->addTile(Position{10, 10, 7});
  map.addHouse(std::move(h));
  require(map.getHouse(1) != nullptr, "addHouse failed");

  require(map.upsertWaypoint("WpA", Position{10, 10, 7}), "upsert WpA failed");
  require(map.upsertWaypoint("WpB", Position{10, 10, 7}), "upsert WpB failed");

  auto *tile = map.getOrCreateTile(Position{10, 10, 7});
  auto g = std::make_unique<Item>(106);
  g->setType(cd.getItemTypeByServerId(106));
  tile->setGround(std::move(g));
  auto lb = std::make_unique<Item>(11698);
  lb->setType(cd.getItemTypeByServerId(11698));
  for (int i = 0; i < 38; ++i) {
    auto c = std::make_unique<Item>(3031, 50);
    c->setType(cd.getItemTypeByServerId(3031));
    lb->addContainerItem(std::move(c));
  }
  tile->addItem(std::move(lb));

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ImGui::GetIO().FontDefault = ImGui::GetIO().Fonts->AddFontDefault();
  unsigned char *px = nullptr;
  int fw = 0, fh = 0;
  ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&px, &fw, &fh);
  Typography::setBaseSize(15.0f);

  MapViewCamera camera;
  camera.setViewport({0.0f, 0.0f}, {1280.0f, 800.0f});
  camera.setZoom(1.0f);
  camera.centerOnTile(Position{10, 10, 7});

  ViewSettings vs;
  vs.show_tooltips = true;
  vs.show_houses = true;
  vs.show_zones = true;
  vs.show_waypoints = true;

  // Verify ZoneOverlay draws zone wash geometry with zero text vertices.
  // (ImDrawList with no font text calls keeps text glyphs absent: check via
  //  custom ZoneOverlay + MapCardOverlay render.)
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    Rendering::ZoneOverlay zov;
    const int vtx_before = dl->VtxBuffer.Size;
    zov.render(dl, camera, &map, 7, true, true);
    const int vtx_after = dl->VtxBuffer.Size;
    require(vtx_after > vtx_before, "ZoneOverlay must emit wash/border geometry");
  });

  MapCardOverlay overlay;
  size_t rebuilds_after_first = 0;
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const int vtx_before = dl->VtxBuffer.Size;
    overlay.render(MapCardRenderParams{
        .draw_list = dl,
        .camera = &camera,
        .map = &map,
        .client_data = &cd,
        .view_settings = &vs,
        .active_house_id = 0u,
        .active_zone_id = 0u,
    });
    require(dl->VtxBuffer.Size > vtx_before,
            "MapCardOverlay must emit card chrome & text geometry");
    rebuilds_after_first = overlay.getCache().getProviderRebuildCount();
  });

  // Dynamic highlight change must NOT rebuild cache or layouts
  const size_t layouts_after_first = overlay.getLayoutRebuildCount();
  TestHarness::runImGuiFrame([&]() {
    overlay.render(MapCardRenderParams{
        .draw_list = ImGui::GetBackgroundDrawList(),
        .camera = &camera,
        .map = &map,
        .client_data = &cd,
        .view_settings = &vs,
        .active_house_id = 1u,
        .active_zone_id = 1u,
    });
  });
  require(overlay.getCache().getProviderRebuildCount() == rebuilds_after_first,
          "Changing active_house_id/active_zone_id must NOT rebuild MapCardCache");
  require(overlay.getLayoutRebuildCount() == layouts_after_first,
          "Stationary frames after frame 1 must NOT rebuild cached TooltipCardLayouts");

  // Dynamic vp_region lookahead: at zoom 0.35f (Item tier), a tall readable
  // book anchored 15 tiles below the bottom edge (168px below viewport) must
  // still be fetched and rendered when its upward card overlaps the viewport.
  {
    ClientDataService look_cd;
    ItemType look_grass;
    look_grass.server_id = look_grass.client_id = 106;
    look_grass.group = ItemGroup::Ground;
    look_grass.name = "grass";
    ItemType look_book;
    look_book.server_id = look_book.client_id = 2821;
    look_book.name = "book";
    look_book.flags = ItemFlag::CanWriteText | ItemFlag::CanReadText;
    look_book.maxTextLen = 1023;
    look_cd.setItems({look_grass, look_book});

    MapViewCamera look_cam;
    look_cam.setViewport({0.0f, 0.0f}, {640.0f, 400.0f});
    look_cam.setZoom(0.35f);
    look_cam.centerOnTile(Position{10, 10, 7});
    const Position bottom_edge = look_cam.screenToTile({320.0f, 400.0f});
    const Position south_anchor{10, bottom_edge.y + 15, 7};
    ChunkedMap look_map;
    look_map.createNew(128, 128, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
    auto *st = look_map.getOrCreateTile(south_anchor);
    auto sg = std::make_unique<Item>(106);
    sg->setType(look_cd.getItemTypeByServerId(106));
    st->setGround(std::move(sg));
    auto sb = std::make_unique<Item>(2821);
    sb->setType(look_cd.getItemTypeByServerId(2821));
    std::string book_text;
    for (int i = 1; i <= 15; ++i) {
      if (i > 1) book_text.push_back('\n');
      book_text += "Lookahead readable line " + std::to_string(i);
    }
    sb->setText(book_text);
    st->addItem(std::move(sb));

    MapCardOverlay look_overlay;
    TestHarness::runImGuiFrame([&]() {
      look_overlay.render(MapCardRenderParams{
          .draw_list = ImGui::GetBackgroundDrawList(),
          .camera = &look_cam,
          .map = &look_map,
          .client_data = &look_cd,
          .view_settings = &vs,
      });
    });
    require(look_overlay.getLastVisibleCardCount() >= 1u,
            "Dynamic vp_region lookahead must fetch upward-floating card anchored 15 tiles below viewport");
  }

  // SingleTileOverride skips overridden anchor
  SingleTileOverride ov(Position{10, 10, 7});
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const int vtx_before = dl->VtxBuffer.Size;
    overlay.render(MapCardRenderParams{
        .draw_list = dl,
        .camera = &camera,
        .map = &map,
        .client_data = &cd,
        .view_settings = &vs,
        .tile_overrides = &ov,
    });
    require(dl->VtxBuffer.Size == vtx_before,
            "MapCardOverlay must skip tiles masked by ITileOverrideProvider");
  });

  // show_as_minimap and LOD mode suppress rendering
  vs.show_as_minimap = true;
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const int vtx_before = dl->VtxBuffer.Size;
    overlay.render(MapCardRenderParams{
        .draw_list = dl, .camera = &camera, .map = &map, .client_data = &cd, .view_settings = &vs});
    require(dl->VtxBuffer.Size == vtx_before, "show_as_minimap must suppress MapCardOverlay");
  });
  vs.show_as_minimap = false;
  overlay.setLODMode(true);
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const int vtx_before = dl->VtxBuffer.Size;
    overlay.render(MapCardRenderParams{
        .draw_list = dl, .camera = &camera, .map = &map, .client_data = &cd, .view_settings = &vs});
    require(dl->VtxBuffer.Size == vtx_before, "LOD mode must suppress MapCardOverlay");
  });

  // Render single PrefixPlus + stackCount card directly to exercise std::to_chars badge
  TooltipCardData bag_card;
  bag_card.title = "Loot Bag";
  bag_card.subtitle = "Item | #11698";
  bag_card.accent = TooltipCardAccent::Item;
  TooltipSpatialGrid grid;
  grid.title = "Contents (38/60)";
  grid.cols = 5;
  grid.rows = 1;
  grid.slots.push_back(TooltipTileSlot{.itemId = 3031u, .stackCount = 50u});
  grid.slots.push_back(TooltipTileSlot{.overflowCount = 28u, .overflowStyle = TooltipOverflowStyle::PrefixPlus});
  bag_card.spatialGrids.push_back(grid);
  TestHarness::runImGuiFrame([&]() {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const auto lay = computeTooltipCardLayout(bag_card, measureTooltipTextImGui, 1.0f,
                                              {.textMetrics = queryTooltipTextMetricsImGui(),
                                               .stackSectionsVertically = true});
    renderTooltipLayout(dl, ImVec2(20.0f, 20.0f), bag_card, lay,
                        TooltipPaintContext{.clientData = &cd, .highlightActive = true});
    require(dl->VtxBuffer.Size > 0, "renderTooltipLayout must draw PrefixPlus + stack badge");
  });
}

void testDeclarativeActionTableMatchesExpectedActions() {
  constexpr std::array<const char *, 5> kExpected{{
      Domain::Actions::SHOW_TOOLTIPS,
      Domain::Actions::SHOW_HOUSES,
      Domain::Actions::SHOW_ZONES,
      Domain::Actions::SHOW_TOWNS,
      Domain::Actions::SHOW_WAYPOINTS,
  }};
  ViewSettings vs;
  for (const char *id : kExpected) {
    const auto *b = findViewOverlayToggleBinding(id);
    require(b != nullptr && b->flag != nullptr,
            std::string("Missing ViewOverlayToggleBinding for ") + id);
    const bool before = vs.*(b->flag);
    require(handleViewOverlayToggleAction(id, vs) && vs.*(b->flag) == !before,
            std::string("Toggle failed for ") + id);
  }
}

} // namespace

TME_TEST_MAIN(MapCardLayoutAndOverlayTests) try {
  testAccentDistinctnessAndWcagContrast();
  testVerticalLayoutTextWellContainerAndDpi();
  testWorldSpaceCullingLightAccentAndHoverPopToFront();
  testOverlayHarmonizationAndEndToEndRender();
  testDeclarativeActionTableMatchesExpectedActions();
  MapCardInteractionCases::runAll();
  MapCardInteractionCases::testMenuBarMapCardsViewSubmenuAndQuickToggleButton();
  MapCardDeckAndChordCases::runAll();
  std::cout << "MapCardLayoutAndOverlayTests PASSED\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "MapCardLayoutAndOverlayTests FAILED: " << e.what() << '\n';
  return 1;
}
