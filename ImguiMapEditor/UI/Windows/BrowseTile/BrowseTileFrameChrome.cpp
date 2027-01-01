#include "UI/Windows/BrowseTile/BrowseTileFrameChrome.h"

#include "Core/TileIndicatorTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/Properties/PropertyPlanner.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "UI/Widgets/Properties/TileStackVisuals.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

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
                    bool bottom_line) {
  const ImU32 bg = resolvePaneBarBg();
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

} // namespace

StackHeaderResult renderStackHeader(const ChromeRenderContext &ctx,
                                    const StackHeaderState &state, float width,
                                    float height) {
  const ImVec2 hdr_min = ImGui::GetCursorScreenPos();
  const ImVec2 hdr_max(hdr_min.x + width, hdr_min.y + height);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawBarSurface(dl, hdr_min, hdr_max, false, true);

  const float btn_sz = std::max(22.0f, height - 8.0f);
  constexpr float kFlagGap = 3.0f;
  constexpr float kSepPad = 4.0f;
  constexpr float kSepW = 1.0f;
  const float flags_w = btn_sz * 4.0f + kFlagGap * 3.0f;
  const float right_w = flags_w + kSepPad * 2.0f + kSepW + btn_sz;
  const float flags_start_x =
      std::max(hdr_min.x + kBarPadX, hdr_max.x - kBarPadX - right_w);
  const float left_max_x =
      std::max(hdr_min.x + kBarPadX, flags_start_x - 6.0f);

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
    std::array<char, 24> count_buf{};
    const std::string_view count_txt =
        MapEditor::Utils::formatToStack(count_buf, "({})", state.item_count);
    const ImVec2 sz =
        ImGui::CalcTextSize(count_txt.data(), count_txt.data() + count_txt.size());
    if (cursor_x + sz.x <= left_max_x) {
      dl->AddText(
          ImVec2(cursor_x, std::floor(hdr_min.y + (height - sz.y) * 0.5f)),
          ImGui::ColorConvertFloat4ToU32(SC::MutedText()),
          count_txt.data(), count_txt.data() + count_txt.size());
    }
  }
  dl->PopClipRect();

  StackHeaderResult res{};
  if (!ctx.tile) {
    return res;
  }

  const Domain::TileFlag flags = ctx.tile->getFlags();
  const bool has_ground = ctx.tile->hasGround();
  const bool is_house_tile = ctx.tile->isHouseTile();
  const float btn_y = std::floor(hdr_min.y + (height - btn_sz) * 0.5f);

  auto draw_flag = [&](int idx, const char *id, const char *icon,
                       Domain::TileFlag flag, const char *label,
                       const ImVec4 &active_color) {
    ImGui::SetCursorScreenPos(ImVec2(
        flags_start_x + static_cast<float>(idx) * (btn_sz + kFlagGap), btn_y));
    const bool active = Domain::hasFlag(flags, flag);
    const bool house_pz_locked =
        active && flag == Domain::TileFlag::ProtectionZone && is_house_tile;
    const bool can_toggle =
        ctx.has_session && (active ? !house_pz_locked : has_ground);
    const char *hint = can_toggle        ? " (click to toggle)"
                       : house_pz_locked ? " (required by house tile)"
                                         : " (requires ground)";
    std::array<char, 96> tip_buf{};
    const std::string_view tip = MapEditor::Utils::formatToStack(
        tip_buf, "{}: {}{}", label, active ? "Yes" : "No", hint);

    if (Utils::RenderSquareIconButton(id, icon, tip.data(), active,
                                      !can_toggle, active_color, btn_sz)) {
      res.toggle_flag = TileFlagToggleRequest{flag, label};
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

  const float sep_x = std::floor(flags_start_x + flags_w + kSepPad);
  dl->AddLine(ImVec2(sep_x, hdr_min.y + 6.0f), ImVec2(sep_x, hdr_max.y - 6.0f),
              resolveSoftBorderCol(), 1.0f);

  const float trash_x = flags_start_x + flags_w + kSepPad * 2.0f + kSepW;
  const char *del_tip =
      state.can_delete ? "Delete selected (Del)" : "Nothing selected to delete";
  ImGui::SetCursorScreenPos(ImVec2(trash_x, btn_y));
  if (state.can_delete) {
    ImGui::PushStyleColor(ImGuiCol_Text, SC::DangerText());
  }
  if (Utils::RenderSquareIconButton("BTStackDelete", ICON_FA_TRASH, nullptr,
                                    false, !state.can_delete, SC::DANGER,
                                    btn_sz)) {
    res.delete_requested = true;
  }
  if (state.can_delete) {
    ImGui::PopStyleColor(1);
  }
  Utils::SetTooltipOnHover(del_tip, ImGuiHoveredFlags_AllowWhenDisabled);

  return res;
}

bool renderInspectorHeader(const ChromeRenderContext &ctx,
                           const PropertyTarget &target,
                           const InspectorHeaderState &state, float width,
                           float height) {
  const ImVec2 hdr_min = ImGui::GetCursorScreenPos();
  const ImVec2 hdr_max(hdr_min.x + width, hdr_min.y + height);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawBarSurface(dl, hdr_min, hdr_max, false, true);

  std::array<char, 48> title_fallback_buf{};
  std::string_view title = "Inspector";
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
        title = (item_type && !item_type->name.empty())
                    ? std::string_view(item_type->name)
                    : MapEditor::Utils::formatToStack(
                          title_fallback_buf, "Item #{}", item->getServerId());
      }
    } else if (target.kind == PropertyTargetKind::Creature) {
      creature = ctx.tile->findCreatureByInstanceId(target.instance_id);
      if (creature) {
        title = creature->name.empty() ? std::string_view("Unnamed Creature")
                                       : std::string_view(creature->name);
      }
    } else if (target.kind == PropertyTargetKind::Spawn &&
               ctx.tile->getSpawn()) {
      is_spawn = true;
      const bool split_mode =
          ctx.map && ctx.map->getFormatProfile().usesSplitSpawns();
      title = (split_mode && ctx.tile->getSpawn()->isNpcOnly())
                  ? "NPC Spawn Point"
                  : ((split_mode && ctx.tile->getSpawn()->isMonsterOnly())
                         ? "Monster Spawn Point"
                         : "Spawn Point");
    }
  }

  const float btn_h = std::max(22.0f, height - 8.0f);
  const float btn_y = std::floor(hdr_min.y + (height - btn_h) * 0.5f);
  constexpr const char *kDefaultCta =
      ICON_FA_UP_RIGHT_FROM_SQUARE " Properties";
  const bool use_default_cta =
      (state.cta_label == nullptr ||
       std::string_view(state.cta_label) == "Properties");
  std::array<char, 64> custom_cta_buf{};
  const char *cta_cstr = kDefaultCta;
  if (!use_default_cta) {
    cta_cstr = MapEditor::Utils::formatToStack(
                   custom_cta_buf, ICON_FA_UP_RIGHT_FROM_SQUARE " {}",
                   state.cta_label)
                   .data();
  }
  const float full_btn_w = ImGui::CalcTextSize(cta_cstr).x + 16.0f;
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
    const bool split_mode =
        ctx.map && ctx.map->getFormatProfile().usesSplitSpawns();
    const Core::TileIndicatorType sp_ind =
        (split_mode && ctx.tile && ctx.tile->getSpawn() &&
         ctx.tile->getSpawn()->isNpcOnly())
            ? Core::TileIndicatorType::NpcSpawn
            : Core::TileIndicatorType::Spawn;
    UI::drawTileIndicator(dl, sp_ind, icon_min, icon_max);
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
      if (const Core::UiTextureRegion reg =
              Properties::resolveCreatureDirectionRegion(*creature, hdr_ctx,
                                                         creature->direction);
          reg.isValid()) {
        const Utils::FittedRect fit = Utils::FitSpriteInSlot(
            icon_min, icon_max,
            static_cast<float>(std::max<uint16_t>(1u, reg.width)),
            static_cast<float>(std::max<uint16_t>(1u, reg.height)));
        UI::addImageNearest(dl, reg.texture,
                            ImVec2(fit.min_x, fit.min_y),
                            ImVec2(fit.max_x, fit.max_y),
                            ImVec2(reg.u0, reg.v0), ImVec2(reg.u1, reg.v1),
                            IM_COL32_WHITE);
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

  const float title_max_x = std::max(cursor_x, btn_x - 8.0f);
  const ImVec2 title_min(cursor_x, hdr_min.y);
  const ImVec2 title_max(title_max_x, hdr_max.y);
  float title_w = 0.0f;
  dl->PushClipRect(title_min, title_max, true);
  {
    Typography::ScopedFont bold_f(Typography::Role::Body,
                                  Typography::Weight::Bold);
    const ImVec2 sz =
        ImGui::CalcTextSize(title.data(), title.data() + title.size());
    title_w = sz.x;
    dl->AddText(ImVec2(cursor_x, std::floor(hdr_min.y + (height - sz.y) * 0.5f)),
                ImGui::ColorConvertFloat4ToU32(SC::HeaderText()),
                title.data(), title.data() + title.size());
  }
  dl->PopClipRect();

  const float avail_title_w = title_max_x - cursor_x;
  if (avail_title_w > 0.0f && title_w > avail_title_w &&
      ImGui::IsWindowHovered(ImGuiHoveredFlags_None) &&
      ImGui::IsMousePosValid() &&
      ImGui::IsMouseHoveringRect(title_min, title_max)) {
    std::array<char, 160> tip_buf{};
    const std::string_view full_tip =
        item ? MapEditor::Utils::formatToStack(tip_buf, "{} (SID: {})", title,
                                               item->getServerId())
             : title;
    if (ImGui::BeginTooltip()) {
      ImGui::TextUnformatted(full_tip.data(),
                             full_tip.data() + full_tip.size());
      ImGui::EndTooltip();
    }
  }

  const char *cta_tip = state.can_open_properties
                            ? "Open full Properties window"
                            : "Select an entity to open Properties";
  ImGui::SetCursorScreenPos(ImVec2(btn_x, btn_y));
  if (compact_icon_only) {
    return Utils::RenderSquareIconButton(
        "BTInspectorCta", ICON_FA_UP_RIGHT_FROM_SQUARE, cta_tip, false,
        !state.can_open_properties, SC::INFO, btn_h);
  }
  return drawCompactActionButton("BTInspectorCta", cta_cstr, cta_tip, btn_h,
                                 !state.can_open_properties);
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
  drawBarSurface(dl, pos, sp_max, true, true);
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
