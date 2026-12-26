#include "UI/Widgets/Properties/TeleportPreviewWidget.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include "Utils/PositionUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <imgui.h>
#include <optional>
#include <utility>

namespace MapEditor::UI::Properties {

namespace {

constexpr float kTilePx = Config::Rendering::TILE_SIZE;
constexpr int kFullCols = Config::Preview::WIDTH_TILES;  // 15
constexpr int kFullRows = Config::Preview::HEIGHT_TILES; // 11
constexpr int kFullFboW = kFullCols * Config::Rendering::TILE_DIMENSION; // 480
constexpr int kFullFboH = kFullRows * Config::Rendering::TILE_DIMENSION; // 352
constexpr float kFullPreviewMaxW = static_cast<float>(kFullFboW);        // 480
constexpr int kCompactGridTiles = 5;

[[nodiscard]] ImVec4 centerAccentForStatus(TeleportDestStatus status) {
  switch (status) {
  case TeleportDestStatus::Walkable:
    return SemanticColors::SuccessText();
  case TeleportDestStatus::Blocking:
    return SemanticColors::WarningText();
  case TeleportDestStatus::VoidTile:
  case TeleportDestStatus::OutOfBounds:
    return SemanticColors::DangerText();
  case TeleportDestStatus::Unset:
  default:
    return ImGui::GetStyleColorVec4(ImGuiCol_Border);
  }
}

void drawCenteredPlaceholderText(ImDrawList *dl, ImVec2 origin,
                                 ImVec2 preview_max, const char *text) {
  if (!text || text[0] == '\0') return;
  Typography::ScopedFont small_font(Typography::Role::Small);
  const ImVec2 sz = ImGui::CalcTextSize(text);
  const float x = std::floor(origin.x + (preview_max.x - origin.x - sz.x) * 0.5f);
  const float y = std::floor(origin.y + (preview_max.y - origin.y - sz.y) * 0.5f);
  dl->AddText(ImVec2(x, y),
              ImGui::ColorConvertFloat4ToU32(SemanticColors::MutedText()), text);
}

void drawMinimapReticle(ImDrawList *dl, float cx, float cy, float px_per_tile,
                        TeleportDestStatus status) {
  const ImU32 col = (status == TeleportDestStatus::OutOfBounds)
                        ? IM_COL32(255, 96, 96, 255)
                        : IM_COL32(90, 232, 255, 255);
  constexpr ImU32 kHalo = IM_COL32(0, 0, 0, 220);
  constexpr float kGap = 5.0f;
  constexpr float kArm = 18.0f;
  auto arm = [&](ImVec2 a, ImVec2 b) {
    dl->AddLine(a, b, kHalo, 3.5f);
    dl->AddLine(a, b, col, 1.5f);
  };
  arm(ImVec2(cx - kGap - kArm, cy), ImVec2(cx - kGap, cy));
  arm(ImVec2(cx + kGap, cy), ImVec2(cx + kGap + kArm, cy));
  arm(ImVec2(cx, cy - kGap - kArm), ImVec2(cx, cy - kGap));
  arm(ImVec2(cx, cy + kGap), ImVec2(cx, cy + kGap + kArm));

  const float box_r = std::max(3.0f, px_per_tile * 0.5f);
  dl->AddRect(ImVec2(cx - box_r - 1.0f, cy - box_r - 1.0f),
              ImVec2(cx + box_r + 1.0f, cy + box_r + 1.0f), kHalo, 0.0f, 0, 2.0f);
  dl->AddRect(ImVec2(cx - box_r, cy - box_r), ImVec2(cx + box_r, cy + box_r),
              col, 0.0f, 0, 1.5f);
}

void drawMinimapBounds(ImDrawList *dl, ImVec2 origin, ImVec2 preview_max,
                       const Domain::ChunkedMap &map,
                       const Domain::Position &dest, float px_per_tile_x,
                       float px_per_tile_y) {
  const float map_w = static_cast<float>(map.getWidth());
  const float map_h = static_cast<float>(map.getHeight());
  if (map_w <= 0.0f || map_h <= 0.0f) return;

  const float cx = origin.x + (preview_max.x - origin.x) * 0.5f;
  const float cy = origin.y + (preview_max.y - origin.y) * 0.5f;
  const float center_wx = static_cast<float>(dest.x) + 0.5f;
  const float center_wy = static_cast<float>(dest.y) + 0.5f;
  const ImVec2 b_min(cx + (0.0f - center_wx) * px_per_tile_x,
                     cy + (0.0f - center_wy) * px_per_tile_y);
  const ImVec2 b_max(cx + (map_w - center_wx) * px_per_tile_x,
                     cy + (map_h - center_wy) * px_per_tile_y);
  dl->PushClipRect(origin, preview_max, true);
  dl->AddRect(b_min, b_max, IM_COL32(160, 175, 200, 96), 0.0f, 0, 1.0f);
  dl->PopClipRect();
}

void renderGameCanvas(const std::optional<Domain::Position> &dest, int cols,
                      int rows, float preview_w, float preview_h,
                      TeleportDestStatus status,
                      const TeleportPreviewContext &ctx) {
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const ImVec2 preview_max(origin.x + preview_w, origin.y + preview_h);
  ImGui::Dummy(ImVec2(preview_w, preview_h));

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec4 frame_bg = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
  const ImU32 bg_col = ImGui::ColorConvertFloat4ToU32(SemanticColors::Darken(
      frame_bg, SemanticColors::IsLightTheme() ? 0.04f : 0.08f));
  dl->AddRectFilled(origin, preview_max, bg_col, 3.0f);

  bool drew_texture = false;
  if (dest.has_value() && ctx.map != nullptr &&
      status != TeleportDestStatus::OutOfBounds && ctx.provider &&
      ctx.provider->acquire_game_preview) {
    const Core::TeleportPreviewTexture tex =
        ctx.provider->acquire_game_preview(*dest, kFullFboW, kFullFboH);
    if (tex.isValid()) {
      ImVec2 uv0(tex.uv0_x, tex.uv0_y);
      ImVec2 uv1(tex.uv1_x, tex.uv1_y);
      if (ctx.compact) {
        // Exact center 5x5 tile sub-rect inside the 15x11 game FBO:
        // columns 5..9 of 15 and rows 3..7 of 11.
        uv0.x = std::lerp(tex.uv0_x, tex.uv1_x, 5.0f / 15.0f);
        uv1.x = std::lerp(tex.uv0_x, tex.uv1_x, 10.0f / 15.0f);
        uv0.y = std::lerp(tex.uv0_y, tex.uv1_y, 3.0f / 11.0f);
        uv1.y = std::lerp(tex.uv0_y, tex.uv1_y, 8.0f / 11.0f);
      }
      dl->PushClipRect(origin, preview_max, true);
      dl->AddImage(
          static_cast<ImTextureID>(static_cast<uintptr_t>(tex.texture_id)),
          origin, preview_max, uv0, uv1, IM_COL32_WHITE);
      dl->PopClipRect();
      drew_texture = true;
    }
  }

  if (!dest.has_value()) {
    drawCenteredPlaceholderText(dl, origin, preview_max, "No destination set");
  } else if (status == TeleportDestStatus::OutOfBounds) {
    drawCenteredPlaceholderText(dl, origin, preview_max,
                                "Destination out of bounds");
  } else {
    if (!drew_texture && !ctx.compact) {
      drawCenteredPlaceholderText(dl, origin, preview_max,
                                  "Game preview unavailable");
    }
    const int center_col = cols / 2;
    const int center_row = rows / 2;
    const float cell_w = preview_w / static_cast<float>(cols);
    const float cell_h = preview_h / static_cast<float>(rows);
    const ImVec2 c_min(origin.x + static_cast<float>(center_col) * cell_w,
                       origin.y + static_cast<float>(center_row) * cell_h);
    const ImVec2 c_max(c_min.x + cell_w, c_min.y + cell_h);
    dl->AddRect(ImVec2(c_min.x - 1.0f, c_min.y - 1.0f),
                ImVec2(c_max.x + 1.0f, c_max.y + 1.0f), IM_COL32(0, 0, 0, 190),
                0.0f, 0, 2.0f);
    dl->AddRect(c_min, c_max,
                ImGui::ColorConvertFloat4ToU32(centerAccentForStatus(status)),
                0.0f, 0, 2.0f);
  }

  dl->AddRect(origin, preview_max, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
}

void renderMinimapCanvas(const std::optional<Domain::Position> &dest,
                         float preview_w, float preview_h,
                         TeleportDestStatus status,
                         const TeleportPreviewContext &ctx) {
  const int zoom_step =
      ctx.state ? ctx.state->resolveMinimapZoomStep()
                : TeleportPreviewState::kMinimapZoomSteps[TeleportPreviewState::
                                                              kDefaultMinimapZoomIndex];
  const float tpp =
      ctx.state
          ? ctx.state->resolveMinimapTilesPerPixel()
          : TeleportPreviewState::kMinimapTilesPerPixel
                [TeleportPreviewState::kDefaultMinimapZoomIndex];

  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const ImVec2 preview_max(origin.x + preview_w, origin.y + preview_h);
  // Read-only canvas: InvisibleButton is used strictly for wheel-zoom hover.
  (void)ImGui::InvisibleButton("##TeleMinimapCanvas",
                               ImVec2(preview_w, preview_h));
  const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);

  if (hovered && ctx.state && ImGui::GetIO().MouseWheel != 0.0f) {
    const int delta = (ImGui::GetIO().MouseWheel > 0.0f) ? 1 : -1;
    ctx.state->minimap_zoom_index = std::clamp(
        ctx.state->minimap_zoom_index + delta, 0,
        static_cast<int>(TeleportPreviewState::kMinimapZoomSteps.size()) - 1);
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(origin, preview_max, IM_COL32(10, 12, 16, 255), 3.0f);

  bool drew_texture = false;
  if (dest.has_value() && ctx.map != nullptr &&
      status != TeleportDestStatus::OutOfBounds && ctx.provider &&
      ctx.provider->acquire_minimap_preview) {
    const Core::TeleportPreviewTexture tex =
        ctx.provider->acquire_minimap_preview(*dest, zoom_step, kFullFboW,
                                              kFullFboH);
    if (tex.isValid()) {
      dl->PushClipRect(origin, preview_max, true);
      dl->AddImage(
          static_cast<ImTextureID>(static_cast<uintptr_t>(tex.texture_id)),
          origin, preview_max, ImVec2(tex.uv0_x, tex.uv0_y),
          ImVec2(tex.uv1_x, tex.uv1_y), IM_COL32_WHITE);
      dl->PopClipRect();
      drew_texture = true;
    }
  }

  const float px_per_tile_x =
      (1.0f / tpp) * (preview_w / static_cast<float>(kFullFboW));
  const float px_per_tile_y =
      (1.0f / tpp) * (preview_h / static_cast<float>(kFullFboH));

  if (!dest.has_value()) {
    drawCenteredPlaceholderText(dl, origin, preview_max, "No destination set");
  } else if (status == TeleportDestStatus::OutOfBounds) {
    drawCenteredPlaceholderText(dl, origin, preview_max,
                                "Destination out of bounds");
  } else {
    if (ctx.map != nullptr) {
      drawMinimapBounds(dl, origin, preview_max, *ctx.map, *dest, px_per_tile_x,
                        px_per_tile_y);
    }
    if (!drew_texture) {
      drawCenteredPlaceholderText(dl, origin, preview_max,
                                  "Minimap preview unavailable");
    }
    drawMinimapReticle(dl, std::floor(origin.x + preview_w * 0.5f),
                       std::floor(origin.y + preview_h * 0.5f), px_per_tile_x,
                       status);
  }

  dl->AddRect(origin, preview_max, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
}

} // namespace

TeleportDestStatus evaluateTeleportDestination(
    const Domain::ChunkedMap *map,
    const std::optional<Domain::Position> &dest) noexcept {
  if (!dest.has_value()) return TeleportDestStatus::Unset;
  if (!map || !MapEditor::Utils::isWithinMapBounds(*map, *dest) ||
      dest->x > Config::Map::MAX_SIZE || dest->y > Config::Map::MAX_SIZE) {
    return TeleportDestStatus::OutOfBounds;
  }
  const Domain::Tile *tile = map->getTile(*dest);
  if (!tile || !tile->hasGround()) return TeleportDestStatus::VoidTile;
  return tile->isBlocking() ? TeleportDestStatus::Blocking
                            : TeleportDestStatus::Walkable;
}

TeleportPreviewDimensions
computeResponsiveTeleportPreviewSize(float avail_w, float avail_h) noexcept {
  constexpr float kAspect =
      static_cast<float>(kFullCols) / static_cast<float>(kFullRows);
  constexpr float kInvAspect =
      static_cast<float>(kFullRows) / static_cast<float>(kFullCols);
  constexpr float kMinW = 180.0f;
  constexpr float kMinH = 132.0f; // 180 * 11 / 15

  const float max_w = std::max(120.0f, std::floor(avail_w));
  const float min_w = std::min(max_w, kMinW);
  const float usable_h = std::max(0.0f, std::floor(avail_h - 2.0f));

  float w = min_w;
  if (usable_h >= kMinH) {
    w = std::clamp(std::min(max_w, std::floor(usable_h * kAspect)), min_w,
                   max_w);
  }
  float h = std::max(1.0f, std::round(w * kInvAspect));
  if (usable_h >= kMinH && h > usable_h) {
    h = usable_h;
    w = std::clamp(std::floor(h * kAspect), min_w, max_w);
    h = std::max(1.0f, std::round(w * kInvAspect));
  }
  return TeleportPreviewDimensions{.width = w, .height = h};
}

void renderTeleportPreview(const std::optional<Domain::Position> &dest,
                           const TeleportPreviewContext &ctx) {
  const TeleportDestStatus status = evaluateTeleportDestination(ctx.map, dest);
  if (ctx.compact) {
    const float side =
        std::min(kTilePx * static_cast<float>(kCompactGridTiles),
                 std::max(96.0f, ImGui::GetContentRegionAvail().x));
    renderGameCanvas(dest, kCompactGridTiles, kCompactGridTiles, side, side,
                     status, ctx);
    return;
  }

  auto resolveCanvasDims = [&]() -> std::pair<TeleportPreviewDimensions, float> {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (ctx.responsive_fit) {
      const TeleportPreviewDimensions dims =
          computeResponsiveTeleportPreviewSize(avail.x, avail.y);
      const float ox = std::floor(std::max(0.0f, (avail.x - dims.width) * 0.5f));
      return {dims, ox};
    }
    const float safe_w = std::max(150.0f, avail.x);
    const float pw = std::min(kFullPreviewMaxW, safe_w);
    const float ph =
        std::floor((pw / static_cast<float>(kFullCols)) *
                   static_cast<float>(kFullRows));
    const float ox = std::floor(std::max(0.0f, (safe_w - pw) * 0.5f));
    return {TeleportPreviewDimensions{pw, ph}, ox};
  };

  if (ImGui::BeginTabBar("##TelePreviewTabs", ImGuiTabBarFlags_None)) {
    const auto req =
        ctx.state ? ctx.state->requested_tab : std::optional<TeleportPreviewTab>{};
    const ImGuiTabItemFlags game_flags =
        (req == TeleportPreviewTab::Game) ? ImGuiTabItemFlags_SetSelected : 0;
    const ImGuiTabItemFlags mini_flags =
        (req == TeleportPreviewTab::Minimap) ? ImGuiTabItemFlags_SetSelected : 0;

    if (ImGui::BeginTabItem("Game", nullptr, game_flags)) {
      if (ctx.state) ctx.state->active_tab = TeleportPreviewTab::Game;
      const auto [dims, offset_x] = resolveCanvasDims();
      if (offset_x > 0.0f) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset_x);
      }
      renderGameCanvas(dest, kFullCols, kFullRows, dims.width, dims.height,
                       status, ctx);
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Minimap", nullptr, mini_flags)) {
      if (ctx.state) ctx.state->active_tab = TeleportPreviewTab::Minimap;
      const auto [dims, offset_x] = resolveCanvasDims();
      if (offset_x > 0.0f) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset_x);
      }
      renderMinimapCanvas(dest, dims.width, dims.height, status, ctx);
      ImGui::EndTabItem();
    }
    if (ctx.state) ctx.state->requested_tab.reset();
    ImGui::EndTabBar();
  }
}

TeleportActionButtonsResult
renderTeleportActionButtons(bool picking_active, bool can_go_to,
                            const char *go_to_disabled_tooltip) {
  namespace SC = SemanticColors;
  TeleportActionButtonsResult res{};
  const float avail_w = std::max(150.0f, ImGui::GetContentRegionAvail().x);
  const float bar_w = std::min(kFullPreviewMaxW, avail_w);
  const float offset_x = std::floor(std::max(0.0f, (avail_w - bar_w) * 0.5f));
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const float btn_w = std::floor((bar_w - spacing) * 0.5f);
  const float btn_h = ImGui::GetFrameHeight();

  if (offset_x > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset_x);

  if (picking_active) {
    ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  }
  const char *pick_label = picking_active
                               ? ICON_FA_CROSSHAIRS " Picking... (Esc)"
                               : ICON_FA_CROSSHAIRS " Pick from map";
  if (ImGui::Button(pick_label, ImVec2(btn_w, btn_h))) {
    res.pick_on_map = true;
  }
  if (picking_active) ImGui::PopStyleColor(4);
  setPropertyTooltipOnHover(
      picking_active ? "Cancel map destination picking (Esc or right-click map)"
                     : "Click any tile on the map to set teleport destination");

  ImGui::SameLine(0.0f, spacing);

  if (!can_go_to) ImGui::BeginDisabled(true);
  if (ImGui::Button(ICON_FA_LOCATION_CROSSHAIRS " Go to destination",
                    ImVec2(bar_w - btn_w - spacing, btn_h))) {
    res.go_to_destination = true;
  }
  if (!can_go_to) ImGui::EndDisabled();
  setPropertyTooltipOnHover(
      can_go_to ? "Center map camera on teleport destination"
                : (go_to_disabled_tooltip ? go_to_disabled_tooltip
                                          : "Set a destination to jump"),
      ImGuiHoveredFlags_AllowWhenDisabled);

  return res;
}

bool renderTeleportPickBanner(bool modal_popup_open) {
  namespace SC = SemanticColors;
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(
      ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + 14.0f),
      ImGuiCond_Always, ImVec2(0.5f, 0.0f));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, SC::BadgeBg(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_Border, SC::INFO);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.5f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);

  bool cancel_requested = false;
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking;
  if (ImGui::Begin("##TeleportPickBanner", nullptr, flags)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(
        SC::InfoText(),
        ICON_FA_CROSSHAIRS
        " Pick Teleport Destination: Click any tile (PageUp/PageDown floor, Esc to cancel)");
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) cancel_requested = true;
  }
  ImGui::End();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(2);

  if (!cancel_requested && !modal_popup_open &&
      !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
      ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    cancel_requested = true;
  }
  return cancel_requested;
}

} // namespace MapEditor::UI::Properties
