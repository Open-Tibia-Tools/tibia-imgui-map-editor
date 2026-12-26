#include "UI/Windows/BrowseTile/BrowseTileFrameChrome.h"

#include "Core/TileIndicatorTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Rendering/Core/Texture.h"
#include "Services/Properties/PropertyPlanner.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
#include "UI/Widgets/Properties/TileStackVisuals.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace MapEditor::UI::BrowseTile::FrameChrome {

namespace {

namespace SC = SemanticColors;
namespace PropertyPlanner = Services::Properties::PropertyPlanner;
using Services::Properties::PropertyTarget;
using Services::Properties::PropertyTargetKind;

constexpr float kBarPadX = 8.0f;

[[nodiscard]] ImU32 resolvePaneBarBg() noexcept {
  const ImVec4 win_bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
  ImVec4 hdr_bg = ImGui::GetStyleColorVec4(ImGuiCol_TableHeaderBg);
  if (hdr_bg.w < 0.99f) {
    hdr_bg = SC::detail::BlendRgb(win_bg, hdr_bg, hdr_bg.w, 1.0f);
  }
  return ImGui::ColorConvertFloat4ToU32(hdr_bg);
}

[[nodiscard]] ImU32 resolveSoftBorderCol() noexcept {
  ImVec4 border = ImGui::GetStyleColorVec4(ImGuiCol_Border);
  border.w = std::max(border.w, SC::IsLightTheme() ? 0.55f : 0.45f);
  return ImGui::ColorConvertFloat4ToU32(border);
}

void drawBarSurface(ImDrawList *dl, ImVec2 min_p, ImVec2 max_p, bool top_line,
                    bool bottom_line, bool elevated) {
  const ImU32 bg =
      elevated ? resolvePaneBarBg() : ImGui::GetColorU32(ImGuiCol_WindowBg);
  const ImU32 line = resolveSoftBorderCol();
  dl->AddRectFilled(min_p, max_p, bg);
  if (top_line) {
    dl->AddLine(ImVec2(min_p.x, min_p.y), ImVec2(max_p.x, min_p.y), line, 1.0f);
  }
  if (bottom_line) {
    dl->AddLine(ImVec2(min_p.x, max_p.y - 1.0f),
                ImVec2(max_p.x, max_p.y - 1.0f), line, 1.0f);
  }
}

[[nodiscard]] bool drawCompactActionButton(const char *id, const char *label,
                                           const char *tooltip, float height,
                                           bool disabled) {
  if (disabled) ImGui::BeginDisabled(true);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 0.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);

  ImGui::PushID(id);
  const float btn_w = ImGui::CalcTextSize(label).x + 16.0f;
  const bool clicked = ImGui::Button(label, ImVec2(btn_w, height));
  ImGui::PopID();

  ImGui::PopStyleVar(2);
  if (disabled) ImGui::EndDisabled();

  if (tooltip && tooltip[0] != '\0') {
    Utils::SetTooltipOnHover(tooltip, ImGuiHoveredFlags_AllowWhenDisabled);
  }
  return clicked;
}

[[nodiscard]] std::string
formatTargetFooterMeta(const ChromeRenderContext &ctx,
                       const PropertyTarget &target) {
  if (!ctx.tile || !target.isValid()) {
    return {};
  }
  if (target.kind == PropertyTargetKind::Item) {
    if (const Domain::Item *item = PropertyPlanner::findItemByInstanceId(
            *ctx.tile, target.instance_id)) {
      return std::format("SID: {}", item->getServerId());
    }
    return {};
  }
  if (target.kind == PropertyTargetKind::Creature) {
    if (const Domain::Creature *creature = ctx.tile->getCreature()) {
      return creature->is_npc ? "NPC" : "Monster";
    }
    return {};
  }
  if (target.kind == PropertyTargetKind::Spawn && ctx.tile->getSpawn()) {
    return "Spawn";
  }
  return {};
}

} // namespace

std::optional<TileFlagToggleRequest>
renderStackHeader(const ChromeRenderContext &ctx, size_t item_count,
                  float width, float height) {
  const ImVec2 hdr_min = ImGui::GetCursorScreenPos();
  const ImVec2 hdr_max(hdr_min.x + width, hdr_min.y + height);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawBarSurface(dl, hdr_min, hdr_max, false, true, true);

  const float flag_sz = std::max(22.0f, height - 8.0f);
  constexpr float kFlagGap = 3.0f;
  const float flags_total_w = flag_sz * 4.0f + kFlagGap * 3.0f;
  const float flags_start_x =
      std::max(hdr_min.x + kBarPadX, hdr_max.x - kBarPadX - flags_total_w);
  const float left_max_x =
      std::max(hdr_min.x + kBarPadX + 36.0f, flags_start_x - 6.0f);

  dl->PushClipRect(ImVec2(hdr_min.x + kBarPadX, hdr_min.y),
                   ImVec2(left_max_x, hdr_max.y), true);
  float cursor_x = hdr_min.x + kBarPadX;
  {
    Typography::ScopedFont bold_f(Typography::Role::Body,
                                  Typography::Weight::Bold);
    const ImVec2 sz = ImGui::CalcTextSize("Items");
    dl->AddText(ImVec2(cursor_x, std::floor(hdr_min.y + (height - sz.y) * 0.5f)),
                ImGui::ColorConvertFloat4ToU32(SC::HeaderText()), "Items");
    cursor_x += sz.x + 5.0f;
  }
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    const std::string count_txt = std::format("({})", item_count);
    const ImVec2 sz = ImGui::CalcTextSize(count_txt.c_str());
    dl->AddText(ImVec2(cursor_x, std::floor(hdr_min.y + (height - sz.y) * 0.5f)),
                ImGui::ColorConvertFloat4ToU32(SC::MutedText()),
                count_txt.c_str());
  }
  dl->PopClipRect();

  if (!ctx.tile) {
    return std::nullopt;
  }

  const Domain::TileFlag flags = ctx.tile->getFlags();
  const bool has_ground = ctx.tile->hasGround();
  const bool is_house_tile = ctx.tile->isHouseTile();
  const float flags_y = std::floor(hdr_min.y + (height - flag_sz) * 0.5f);

  std::optional<TileFlagToggleRequest> req;
  auto draw_flag = [&](int idx, const char *id, const char *icon,
                       Domain::TileFlag flag, const char *label,
                       const ImVec4 &active_color) {
    ImGui::SetCursorScreenPos(ImVec2(
        flags_start_x + static_cast<float>(idx) * (flag_sz + kFlagGap),
        flags_y));
    const bool active = Domain::hasFlag(flags, flag);
    const bool house_pz_locked =
        active && flag == Domain::TileFlag::ProtectionZone && is_house_tile;
    const bool can_toggle =
        ctx.has_session && (active ? !house_pz_locked : has_ground);
    const char *hint = can_toggle        ? " (click to toggle)"
                       : house_pz_locked ? " (required by house tile)"
                                         : " (requires ground)";
    const std::string tip =
        std::format("{}: {}{}", label, active ? "Yes" : "No", hint);

    if (Utils::RenderSquareIconButton(id, icon, tip.c_str(), active,
                                      !can_toggle, active_color, flag_sz)) {
      req = TileFlagToggleRequest{flag, label};
    }
  };

  draw_flag(0, "BTPz", ICON_FA_SHIELD, Domain::TileFlag::ProtectionZone,
            "Protection Zone", SC::SAVED);
  draw_flag(1, "BTNoPvp", ICON_FA_HAND, Domain::TileFlag::NoPvp, "No PvP",
            SC::INFO);
  draw_flag(2, "BTNoLogout", ICON_FA_DOOR_CLOSED, Domain::TileFlag::NoLogout,
            "No Logout", SC::WARNING);
  draw_flag(3, "BTPvp", ICON_FA_SKULL, Domain::TileFlag::PvpZone, "PvP Zone",
            SC::DANGER);

  return req;
}

StackFooterAction renderStackFooter(const ChromeRenderContext &ctx,
                                    const StackFooterState &state, float width,
                                    float height) {
  const ImVec2 ftr_min = ImGui::GetCursorScreenPos();
  const ImVec2 ftr_max(ftr_min.x + width, ftr_min.y + height);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawBarSurface(dl, ftr_min, ftr_max, true, false, true);

  const char *up_tip =
      state.can_move_up ? "Move item up in stack"
      : state.is_ground ? "Ground items cannot be reordered"
      : !state.is_item  ? "Select a stacked item to reorder"
                        : "Cannot move item higher in stack";
  const char *down_tip =
      state.can_move_down ? "Move item down in stack"
      : state.is_ground   ? "Ground items cannot be reordered"
      : !state.is_item    ? "Select a stacked item to reorder"
                          : "Cannot move item lower in stack";
  const char *del_tip =
      state.can_delete ? "Delete selected entity (Del)"
                       : "Nothing selected to delete";

  const float btn_sz = std::max(22.0f, ImGui::GetFrameHeight() - 1.0f);
  const float btn_y = std::floor(ftr_min.y + (height - btn_sz) * 0.5f);
  constexpr float kGap = 4.0f;

  StackFooterAction action = StackFooterAction::None;
  ImGui::SetCursorScreenPos(ImVec2(ftr_min.x + kBarPadX, btn_y));
  if (Utils::RenderSquareIconButton("BTStackMoveUp", ICON_FA_ARROW_UP, up_tip,
                                    false, !state.can_move_up, SC::INFO,
                                    btn_sz)) {
    action = StackFooterAction::MoveUp;
  }

  ImGui::SetCursorScreenPos(ImVec2(ftr_min.x + kBarPadX + btn_sz + kGap, btn_y));
  if (Utils::RenderSquareIconButton("BTStackMoveDown", ICON_FA_ARROW_DOWN,
                                    down_tip, false, !state.can_move_down,
                                    SC::INFO, btn_sz)) {
    action = StackFooterAction::MoveDown;
  }

  const float left_end_x = ftr_min.x + kBarPadX + (btn_sz + kGap) * 2.0f;
  const float trash_x = std::max(left_end_x, ftr_max.x - kBarPadX - btn_sz);

  // Centered tile coordinates (+ House #N only on house tiles) clipped cleanly
  const float mid_min_x = left_end_x + 4.0f;
  const float mid_max_x = trash_x - 6.0f;
  if (ctx.tile && mid_max_x > mid_min_x + 16.0f) {
    Typography::ScopedFont small_f(Typography::Role::Small);
    const std::string pos_txt = std::format(
        "({}, {}, {})", ctx.tile_pos.x, ctx.tile_pos.y, ctx.tile_pos.z);
    const ImVec2 pos_sz = ImGui::CalcTextSize(pos_txt.c_str());
    const float text_y = std::floor(ftr_min.y + (height - pos_sz.y) * 0.5f);

    std::string house_txt;
    ImVec2 house_sz(0.0f, 0.0f);
    if (ctx.tile->isHouseTile()) {
      house_txt = std::format("House #{}", ctx.tile->getHouseId());
      house_sz = ImGui::CalcTextSize(house_txt.c_str());
    }

    const float total_w =
        house_txt.empty() ? pos_sz.x : (pos_sz.x + 6.0f + house_sz.x);
    const float avail_mid = mid_max_x - mid_min_x;
    const float draw_x =
        (total_w <= avail_mid)
            ? std::floor(mid_min_x + (avail_mid - total_w) * 0.5f)
            : mid_min_x;

    dl->PushClipRect(ImVec2(mid_min_x, ftr_min.y), ImVec2(mid_max_x, ftr_max.y),
                     true);
    dl->AddText(ImVec2(draw_x, text_y),
                ImGui::ColorConvertFloat4ToU32(SC::MutedText()),
                pos_txt.c_str());
    if (!house_txt.empty()) {
      dl->AddText(ImVec2(draw_x + pos_sz.x + 6.0f, text_y),
                  ImGui::ColorConvertFloat4ToU32(SC::InfoText()),
                  house_txt.c_str());
    }
    dl->PopClipRect();
  }

  ImGui::SetCursorScreenPos(ImVec2(trash_x, btn_y));
  if (state.can_delete) {
    ImGui::PushStyleColor(ImGuiCol_Text, SC::DangerText());
  }
  if (Utils::RenderSquareIconButton("BTStackDelete", ICON_FA_TRASH, del_tip,
                                    false, !state.can_delete, SC::DANGER,
                                    btn_sz)) {
    action = StackFooterAction::Delete;
  }
  if (state.can_delete) {
    ImGui::PopStyleColor(1);
  }

  return action;
}

bool renderInspectorHeader(const ChromeRenderContext &ctx,
                           const PropertyTarget &target,
                           const InspectorHeaderState &state, float width,
                           float height) {
  const ImVec2 hdr_min = ImGui::GetCursorScreenPos();
  const ImVec2 hdr_max(hdr_min.x + width, hdr_min.y + height);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawBarSurface(dl, hdr_min, hdr_max, false, true, true);

  std::string title = "Inspector";
  const Domain::Item *item = nullptr;
  const Domain::ItemType *item_type = nullptr;
  const Domain::Creature *creature = nullptr;
  bool is_spawn = false;

  const Properties::TileStackRenderContext icon_ctx{
      .map = ctx.map,
      .tile = ctx.tile,
      .tile_pos = ctx.tile_pos,
      .client_data = ctx.client_data,
      .sprite_manager = ctx.sprite_manager,
      .technical_items = ctx.technical_items,
  };

  if (ctx.tile && target.isValid()) {
    if (target.kind == PropertyTargetKind::Item) {
      item = PropertyPlanner::findItemByInstanceId(*ctx.tile, target.instance_id);
      if (item) {
        item_type = Properties::TileStackVisuals::resolveItemType(*item, icon_ctx);
        title = Properties::TileStackVisuals::formatItemName(*item, item_type);
      }
    } else if (target.kind == PropertyTargetKind::Creature) {
      creature = ctx.tile->getCreature();
      if (creature) {
        title = creature->name.empty() ? "Unnamed Creature" : creature->name;
      }
    } else if (target.kind == PropertyTargetKind::Spawn &&
               ctx.tile->getSpawn()) {
      is_spawn = true;
      title = "Spawn Point";
    }
  }

  const float btn_h = std::max(22.0f, height - 8.0f);
  const float btn_y = std::floor(hdr_min.y + (height - btn_h) * 0.5f);
  const std::string cta_label = std::format(
      ICON_FA_UP_RIGHT_FROM_SQUARE " {}",
      state.cta_label ? state.cta_label : "Properties");
  const float full_btn_w = ImGui::CalcTextSize(cta_label.c_str()).x + 16.0f;
  const bool compact_icon_only = (width - full_btn_w - kBarPadX * 2.0f < 84.0f);
  const float btn_w = compact_icon_only ? btn_h : full_btn_w;
  const float btn_x =
      std::max(hdr_min.x + kBarPadX, hdr_max.x - kBarPadX - btn_w);

  float cursor_x = hdr_min.x + kBarPadX;
  constexpr float kIconSz = 18.0f;
  const float icon_y = std::floor(hdr_min.y + (height - kIconSz) * 0.5f);
  const ImVec2 icon_min(cursor_x, icon_y);
  const ImVec2 icon_max(cursor_x + kIconSz, icon_y + kIconSz);

  if (is_spawn) {
    UI::drawTileIndicator(dl, Core::TileIndicatorType::Spawn, icon_min,
                          icon_max);
    cursor_x += kIconSz + 6.0f;
  } else if (item) {
    Properties::TileStackVisuals::drawItemRowIcon(dl, *item, item_type,
                                                  icon_min, icon_ctx, 1.0f,
                                                  kIconSz, false);
    cursor_x += kIconSz + 6.0f;
  } else if (creature) {
    bool drew = false;
    if (ctx.client_data && ctx.sprite_manager) {
      const Properties::PropertyHeaderContext hdr_ctx{
          .client_data = ctx.client_data,
          .sprite_manager = ctx.sprite_manager,
          .technical_items = ctx.technical_items,
      };
      if (const auto *tex = Properties::resolveCreatureDirectionTexture(
              *creature, hdr_ctx, creature->direction);
          tex && tex->isValid()) {
        const Utils::FittedRect fit = Utils::FitSpriteInSlot(
            icon_min, icon_max,
            static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
            static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
        dl->AddImage(static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id())),
                     ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
                     ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
        drew = true;
      }
    }
    if (!drew) {
      const char *glyph = creature->is_npc ? ICON_FA_USER : ICON_FA_DRAGON;
      const ImVec2 gsz = ImGui::CalcTextSize(glyph);
      dl->AddText(ImVec2(std::floor(icon_min.x + (kIconSz - gsz.x) * 0.5f),
                         std::floor(icon_min.y + (kIconSz - gsz.y) * 0.5f)),
                  ImGui::ColorConvertFloat4ToU32(
                      creature->is_npc ? SC::InfoText() : SC::DangerText()),
                  glyph);
    }
    cursor_x += kIconSz + 6.0f;
  }

  const float title_max_x = std::max(cursor_x + 24.0f, btn_x - 8.0f);
  dl->PushClipRect(ImVec2(cursor_x, hdr_min.y), ImVec2(title_max_x, hdr_max.y),
                   true);
  {
    Typography::ScopedFont bold_f(Typography::Role::Body,
                                  Typography::Weight::Bold);
    const ImVec2 sz = ImGui::CalcTextSize(title.c_str());
    dl->AddText(ImVec2(cursor_x, std::floor(hdr_min.y + (height - sz.y) * 0.5f)),
                ImGui::ColorConvertFloat4ToU32(SC::HeaderText()),
                title.c_str());
  }
  dl->PopClipRect();

  ImGui::SetCursorScreenPos(ImVec2(btn_x, btn_y));
  if (compact_icon_only) {
    return Utils::RenderSquareIconButton(
        "BTInspectorCta", ICON_FA_UP_RIGHT_FROM_SQUARE,
        "Open full floating Properties window", false,
        !state.can_open_properties, SC::INFO, btn_h);
  }
  return drawCompactActionButton("BTInspectorCta", cta_label.c_str(),
                                 "Open full floating Properties window", btn_h,
                                 !state.can_open_properties);
}

InspectorFooterAction renderInspectorFooter(const ChromeRenderContext &ctx,
                                            const PropertyTarget &target,
                                            const InspectorFooterState &state,
                                            float width, float height) {
  const ImVec2 ftr_min = ImGui::GetCursorScreenPos();
  const ImVec2 ftr_max(ftr_min.x + width, ftr_min.y + height);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawBarSurface(dl, ftr_min, ftr_max, true, false, true);

  const float btn_h = std::max(22.0f, ImGui::GetFrameHeight() - 1.0f);
  const float btn_y = std::floor(ftr_min.y + (height - btn_h) * 0.5f);
  constexpr float kGap = 4.0f;

  const std::string meta = formatTargetFooterMeta(ctx, target);
  float meta_w = 0.0f;
  if (!meta.empty()) {
    Typography::ScopedFont small_f(Typography::Role::Small);
    meta_w = ImGui::CalcTextSize(meta.c_str()).x;
  }

  float left_end_x = ftr_min.x + kBarPadX;
  InspectorFooterAction action = InspectorFooterAction::None;
  if (state.is_teleport) {
    const auto status =
        Properties::evaluateTeleportDestination(ctx.map, state.teleport_dest);
    const bool can_go_to =
        state.teleport_dest.has_value() &&
        status != Properties::TeleportDestStatus::Unset &&
        status != Properties::TeleportDestStatus::OutOfBounds;
    const char *goto_tip =
        can_go_to ? "Center map on teleport destination"
                  : (status == Properties::TeleportDestStatus::OutOfBounds
                         ? "Destination is outside map bounds"
                         : "Set a destination to jump");

    const float pick_text_w =
        ImGui::CalcTextSize(ICON_FA_CROSSHAIRS " Pick").x + 16.0f;
    const float goto_text_w =
        ImGui::CalcTextSize(ICON_FA_LOCATION_CROSSHAIRS " Go To").x + 16.0f;
    const float left_budget =
        std::max(0.0f, (ftr_max.x - kBarPadX) - (ftr_min.x + kBarPadX));
    const bool fit_labels = (pick_text_w + kGap + goto_text_w <= left_budget);

    float x = ftr_min.x + kBarPadX;
    ImGui::SetCursorScreenPos(ImVec2(x, btn_y));
    if (fit_labels) {
      if (drawCompactActionButton("BTTpPick", ICON_FA_CROSSHAIRS " Pick",
                                  "Pick destination on map", btn_h,
                                  !state.can_pick_teleport)) {
        action = InspectorFooterAction::PickTeleport;
      }
      x += pick_text_w + kGap;
      ImGui::SetCursorScreenPos(ImVec2(x, btn_y));
      if (drawCompactActionButton("BTTpGoTo",
                                  ICON_FA_LOCATION_CROSSHAIRS " Go To",
                                  goto_tip, btn_h, !can_go_to)) {
        action = InspectorFooterAction::GoToTeleport;
      }
      left_end_x = x + goto_text_w;
    } else {
      if (Utils::RenderSquareIconButton("BTTpPick", ICON_FA_CROSSHAIRS,
                                        "Pick destination on map", false,
                                        !state.can_pick_teleport, SC::INFO,
                                        btn_h)) {
        action = InspectorFooterAction::PickTeleport;
      }
      x += btn_h + kGap;
      ImGui::SetCursorScreenPos(ImVec2(x, btn_y));
      if (Utils::RenderSquareIconButton("BTTpGoTo", ICON_FA_LOCATION_CROSSHAIRS,
                                        goto_tip, false, !can_go_to, SC::INFO,
                                        btn_h)) {
        action = InspectorFooterAction::GoToTeleport;
      }
      left_end_x = x + btn_h;
    }
  }

  if (!meta.empty()) {
    const float meta_x = std::floor(ftr_max.x - kBarPadX - meta_w);
    if (meta_x >= left_end_x + 8.0f) {
      Typography::ScopedFont small_f(Typography::Role::Small);
      const ImVec2 sz = ImGui::CalcTextSize(meta.c_str());
      dl->AddText(ImVec2(meta_x, std::floor(ftr_min.y + (height - sz.y) * 0.5f)),
                  ImGui::ColorConvertFloat4ToU32(SC::MutedText()), meta.c_str());
    }
  }

  return action;
}

void renderVerticalSplitter(ImVec2 pos, float height, float total_width,
                            float min_ratio, float max_ratio, float &ratio) {
  const ImVec2 sp_max(pos.x + kSplitterW, pos.y + height);
  ImGui::SetCursorScreenPos(pos);
  ImGui::InvisibleButton("##BTSplitH", ImVec2(kSplitterW, height));
  const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
  const bool active = ImGui::IsItemActive();
  if (hovered || active) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  }
  if (active && total_width > 0.0f) {
    ratio = std::clamp(ratio + ImGui::GetIO().MouseDelta.x / total_width,
                       min_ratio, max_ratio);
  }
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float mid_x = std::floor((pos.x + sp_max.x) * 0.5f);
  dl->AddLine(ImVec2(mid_x, pos.y), ImVec2(mid_x, sp_max.y),
              (hovered || active) ? ImGui::ColorConvertFloat4ToU32(SC::INFO)
                                  : resolveSoftBorderCol(),
              1.0f);
}

void renderHorizontalSplitter(ImVec2 pos, float width, float total_height,
                              float min_ratio, float max_ratio, float &ratio) {
  const ImVec2 sp_max(pos.x + width, pos.y + kSplitterH);
  ImGui::SetCursorScreenPos(pos);
  ImGui::InvisibleButton("##BTSplitV", ImVec2(width, kSplitterH));
  const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
  const bool active = ImGui::IsItemActive();
  if (hovered || active) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  }
  if (active && total_height > 0.0f) {
    ratio = std::clamp(ratio + ImGui::GetIO().MouseDelta.y / total_height,
                       min_ratio, max_ratio);
  }
  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawBarSurface(dl, pos, sp_max, true, true, true);
  constexpr float kPillW = 30.0f;
  const float pill_x = std::floor(pos.x + (width - kPillW) * 0.5f);
  const float pill_y = std::floor(pos.y + (kSplitterH - 2.0f) * 0.5f);
  ImVec4 pill_col = (hovered || active) ? SC::INFO : SC::MutedText();
  pill_col.w *= (hovered || active) ? 0.90f : 0.45f;
  dl->AddRectFilled(ImVec2(pill_x, pill_y),
                    ImVec2(pill_x + kPillW, pill_y + 2.0f),
                    ImGui::ColorConvertFloat4ToU32(pill_col), 1.0f);
}

} // namespace MapEditor::UI::BrowseTile::FrameChrome
