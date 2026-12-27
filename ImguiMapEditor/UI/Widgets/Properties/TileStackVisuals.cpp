#include "UI/Widgets/Properties/TileStackVisuals.h"

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <span>
#include <string_view>
#include <utility>

namespace MapEditor::UI::Properties::TileStackVisuals {

namespace {
namespace SC = SemanticColors;
} // namespace

const Domain::ItemType *
resolveItemType(const Domain::Item &item,
                const TileStackRenderContext &ctx) noexcept {
  if (const auto *t = item.getType()) {
    return t;
  }
  return ctx.client_data
             ? ctx.client_data->getItemTypeByServerId(item.getServerId())
             : nullptr;
}

std::string_view formatItemName(const Domain::Item &item,
                                const Domain::ItemType *type,
                                std::span<char> fallback_buf) {
  if (type && !type->name.empty()) {
    return type->name;
  }
  if (fallback_buf.empty()) {
    return {};
  }
  const auto res = std::format_to_n(
      fallback_buf.data(), static_cast<std::ptrdiff_t>(fallback_buf.size() - 1u),
      "Item #{}", item.getServerId());
  const auto len = static_cast<size_t>(res.out - fallback_buf.data());
  fallback_buf[len] = '\0';
  return std::string_view(fallback_buf.data(), len);
}

std::string_view formatItemBadges(const Domain::Item &item,
                                  const Domain::ItemType *type, bool is_ground,
                                  std::span<char> out_buf) {
  if (out_buf.empty()) {
    return {};
  }
  size_t pos = 0u;
  const size_t max_len = out_buf.size() - 1u;

  auto appendLiteral = [&](std::string_view tag) noexcept {
    if (tag.empty()) return;
    const size_t sep = (pos > 0u) ? 1u : 0u;
    if (pos + sep >= max_len) return;
    if (sep != 0u) out_buf[pos++] = ' ';
    const size_t n = std::min(tag.size(), max_len - pos);
    std::copy_n(tag.data(), n, out_buf.data() + pos);
    pos += n;
  };
  auto appendFormatted = [&]<typename... Args>(
                             std::format_string<Args...> fmt, Args &&...args) {
    const size_t sep = (pos > 0u) ? 1u : 0u;
    if (pos + sep >= max_len) return;
    if (sep != 0u) out_buf[pos++] = ' ';
    const auto res = std::format_to_n(
        out_buf.data() + pos, static_cast<std::ptrdiff_t>(max_len - pos), fmt,
        std::forward<Args>(args)...);
    pos = static_cast<size_t>(res.out - out_buf.data());
  };

  if (is_ground) appendLiteral("[GND]");
  if (type && type->isStackable() && item.getCount() > 1u) {
    appendFormatted("x{}", item.getCount());
  }
  if (item.getCharges() > 0u) appendFormatted("Chg:{}", item.getCharges());
  if (item.getActionId() > 0u) appendFormatted("AID:{}", item.getActionId());
  if (item.getUniqueId() > 0u) appendFormatted("UID:{}", item.getUniqueId());
  if (item.getDoorId() > 0u) appendFormatted("Door:{}", item.getDoorId());
  if (item.getTeleportDestination() != nullptr) appendLiteral("[TP]");
  if (item.isContainer()) {
    appendFormatted("[Cont:{}]", item.getContainerItems().size());
  }
  if (!item.getText().empty()) appendLiteral("[Text]");
  if (item.getTier() > 0u) appendFormatted("T{}", item.getTier());

  out_buf[pos] = '\0';
  return std::string_view(out_buf.data(), pos);
}

ImU32 scaleAlphaU32(ImVec4 color, float alpha_scale) noexcept {
  color.w = std::clamp(color.w * alpha_scale, 0.0f, 1.0f);
  return ImGui::ColorConvertFloat4ToU32(color);
}

void drawRowChrome(ImDrawList *dl, ImVec2 row_min, ImVec2 row_max,
                   const RowChromeParams &params,
                   const SlotChromeColors *pre_resolved) {
  if (!dl || params.is_dragging) {
    return;
  }
  const float x0 = std::floor(row_min.x);
  const float y0 = std::floor(row_min.y);
  const float x1 = std::floor(row_max.x);
  const float y1 = std::floor(row_max.y);
  if (x1 <= x0 + 2.0f || y1 <= y0 + 2.0f) {
    return;
  }

  SlotChromeColors local_colors;
  const SlotChromeColors &colors =
      pre_resolved ? *pre_resolved : (local_colors = resolveSlotChromeColors());
  const float r = activeSlotRounding(3.0f, colors.style);

  if (colors.style == Core::SlotStyle::Sunken) {
    if (params.is_selected) {
      dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), colors.wellSelected,
                        0.0f);
      drawPixelSnappedFrame(dl, x0, y0, x1, y1, 2.0f, colors.selectionBorder);
    } else if (params.is_hovered) {
      dl->AddRectFilled(ImVec2(x0 + 1.0f, y0 + 1.0f),
                        ImVec2(x1 - 1.0f, y1 - 1.0f), colors.wellHover, 0.0f);
      dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + 1.0f),
                        colors.outerShadow, 0.0f);
      dl->AddRectFilled(ImVec2(x0, y0 + 1.0f), ImVec2(x0 + 1.0f, y1),
                        colors.outerShadow, 0.0f);
      dl->AddRectFilled(ImVec2(x0 + 1.0f, y1 - 1.0f), ImVec2(x1, y1),
                        colors.outerLip, 0.0f);
      dl->AddRectFilled(ImVec2(x1 - 1.0f, y0 + 1.0f), ImVec2(x1, y1 - 1.0f),
                        colors.outerLip, 0.0f);
    } else if (params.is_border) {
      const ImVec4 tint =
          SC::FieldTint(SC::WARNING, colors.isLightTheme ? 0.13f : 0.11f);
      dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1),
                        ImGui::ColorConvertFloat4ToU32(tint), 0.0f);
    }
  } else {
    if (params.is_selected) {
      dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1),
                        ImGui::ColorConvertFloat4ToU32(
                            SC::FieldTint(SC::INFO, 0.20f)),
                        r);
      ImVec4 sel_border = SC::INFO;
      sel_border.w = colors.isLightTheme ? 0.80f : 0.85f;
      drawContainedStroke(dl, x0, y0, x1, y1,
                          ImGui::ColorConvertFloat4ToU32(sel_border), r, 1.5f);
    } else if (params.is_hovered) {
      dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1),
                        ImGui::GetColorU32(ImGuiCol_FrameBgHovered), r);
    } else if (params.is_border) {
      const ImVec4 tint =
          SC::FieldTint(SC::WARNING, colors.isLightTheme ? 0.13f : 0.11f);
      dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1),
                        ImGui::ColorConvertFloat4ToU32(tint), r);
    }
  }

  if (params.is_border) {
    ImVec4 bar_col = SC::WARNING;
    bar_col.w = colors.isLightTheme ? 0.85f : 0.78f;
    const float bar_x = params.is_selected ? (x0 + 2.0f) : (x0 + 1.0f);
    dl->AddRectFilled(ImVec2(bar_x, y0 + 3.0f), ImVec2(bar_x + 2.5f, y1 - 3.0f),
                      ImGui::ColorConvertFloat4ToU32(bar_col),
                      activeSlotRounding(1.0f, colors.style));
  }
}

void drawRowWellChrome(ImDrawList *dl, ImVec2 icon_min, ImVec2 icon_max,
                       float alpha_scale,
                       const SlotChromeColors *pre_resolved) {
  drawSpriteSlotChrome(dl, icon_min, icon_max, {.alpha_scale = alpha_scale},
                       pre_resolved);
}

void drawItemRowIcon(ImDrawList *dl, const Domain::Item &item,
                     const Domain::ItemType *type, ImVec2 icon_min,
                     const TileStackRenderContext &ctx, float alpha_scale,
                     float box_size, bool draw_frame) {
  const ImVec2 icon_max(icon_min.x + box_size, icon_min.y + box_size);
  if (draw_frame) {
    drawRowWellChrome(dl, icon_min, icon_max, alpha_scale);
  }

  const float pad = draw_frame ? (box_size >= 24.0f ? 2.0f : 1.0f) : 0.0f;
  const ImVec2 inner_min(icon_min.x + pad, icon_min.y + pad);
  const ImVec2 inner_max(icon_max.x - pad, icon_max.y - pad);
  renderItemSlotIcon(
      dl, item, type, inner_min, inner_max,
      {.client_data = ctx.client_data,
       .sprite_manager = ctx.sprite_manager,
       .technical_items = ctx.technical_items},
      alpha_scale);
}

void drawPressHoldLiftChrome(ImDrawList *dl, ImVec2 row_min, ImVec2 row_max,
                             float hold_t, float pulse) {
  const float r = activeSlotRounding(3.0f);
  const ImVec4 lift_bg =
      SC::FieldTint(SC::INFO, 0.16f + 0.06f * hold_t + 0.03f * pulse);
  ImVec4 lift_border = SC::INFO;
  lift_border.w = 0.45f + 0.30f * hold_t;
  const ImVec2 card_min(std::floor(row_min.x + 1.0f),
                        std::floor(row_min.y + 1.0f));
  const ImVec2 card_max(std::floor(row_max.x - 1.0f),
                        std::floor(row_max.y - 1.0f));
  dl->AddRectFilled(card_min, card_max, ImGui::ColorConvertFloat4ToU32(lift_bg),
                    r);
  drawContainedStroke(dl, card_min.x, card_min.y, card_max.x, card_max.y,
                      ImGui::ColorConvertFloat4ToU32(lift_border), r, 1.25f);
}

void drawDragGhostChrome(ImDrawList *dl, ImVec2 row_min, ImVec2 row_max) {
  const float r = activeSlotRounding(3.0f);
  const ImVec2 card_min(std::floor(row_min.x + 1.0f),
                        std::floor(row_min.y + 1.0f));
  const ImVec2 card_max(std::floor(row_max.x - 1.0f),
                        std::floor(row_max.y - 1.0f));
  dl->AddRectFilled(
      card_min, card_max,
      scaleAlphaU32(ImGui::GetStyleColorVec4(ImGuiCol_FrameBg), 0.35f), r);
  drawContainedStroke(
      dl, card_min.x, card_min.y, card_max.x, card_max.y,
      scaleAlphaU32(ImGui::GetStyleColorVec4(ImGuiCol_Border), 0.55f), r, 1.0f);
}

void drawItemRowContent(ImDrawList *dl, ImVec2 row_min, ImVec2 row_max,
                        const Domain::Item &item, const Domain::ItemType *type,
                        const RowVisualParams &params,
                        const TileStackRenderContext &ctx) {
  const bool is_movable = !params.is_ground;
  dl->PushClipRect(row_min, row_max, true);

  if (is_movable) {
    Typography::ScopedFont small_f(Typography::Role::Small);
    const ImVec2 grip_sz = ImGui::CalcTextSize(ICON_FA_GRIP_VERTICAL);
    const bool emphasize = params.is_hovered || params.lift_y < 0.0f;
    const ImVec4 grip_col = emphasize ? SC::TextPrimary() : SC::MutedText();
    const float grip_alpha =
        (emphasize ? 0.85f : 0.55f) * params.content_alpha;
    dl->AddText(
        ImVec2(std::floor(row_min.x + (kGripColWidth - grip_sz.x) * 0.5f),
               std::floor(row_min.y + (kRowHeight - grip_sz.y) * 0.5f +
                          params.lift_y)),
        scaleAlphaU32(grip_col, grip_alpha), ICON_FA_GRIP_VERTICAL);
  }

  float text_max_x = row_max.x - 6.0f;
  if (params.is_border) {
    Typography::ScopedFont small_f(Typography::Role::Small);
    constexpr const char *kBorderCue = "Border";
    const ImVec2 cue_sz = ImGui::CalcTextSize(kBorderCue);
    const float cue_x = std::floor(row_max.x - cue_sz.x - 8.0f);
    const float cue_y =
        std::floor(row_min.y + (kRowHeight - cue_sz.y) * 0.5f + params.lift_y);
    dl->AddText(ImVec2(cue_x, cue_y),
                scaleAlphaU32(SC::MutedText(), params.content_alpha),
                kBorderCue);
    text_max_x = std::max(row_min.x + kGripColWidth + kIconBoxSize + 12.0f,
                          cue_x - 8.0f);
  }

  const float icon_x = row_min.x + kGripColWidth + 2.0f;
  const float icon_y = std::floor(
      row_min.y + (kRowHeight - kIconBoxSize) * 0.5f + params.lift_y);
  drawItemRowIcon(dl, item, type, ImVec2(icon_x, icon_y), ctx,
                  params.content_alpha);

  const float text_x = icon_x + kIconBoxSize + 8.0f;
  std::array<char, 64> name_buf{};
  const std::string_view name = formatItemName(item, type, name_buf);
  dl->PushClipRect(ImVec2(text_x, row_min.y), ImVec2(text_max_x, row_max.y),
                   true);
  {
    Typography::ScopedFont bold_f(Typography::Role::Body,
                                  Typography::Weight::Bold);
    dl->AddText(ImVec2(text_x, std::floor(row_min.y + 3.0f + params.lift_y)),
                scaleAlphaU32(SC::HeaderText(), params.content_alpha),
                name.data(), name.data() + name.size());
  }
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    std::array<char, 192> badges_buf{};
    const std::string_view badges =
        formatItemBadges(item, type, params.is_ground, badges_buf);
    std::array<char, 224> meta_buf{};
    const std::string_view meta =
        badges.empty()
            ? MapEditor::Utils::formatToStack(meta_buf, "SID: {}",
                                              item.getServerId())
            : MapEditor::Utils::formatToStack(meta_buf, "SID: {}  {}",
                                              item.getServerId(), badges);
    const float meta_y = std::floor(
        row_max.y - ImGui::GetTextLineHeight() - 3.0f + params.lift_y);
    dl->AddText(ImVec2(text_x, meta_y),
                scaleAlphaU32(SC::MutedText(), params.content_alpha),
                meta.data(), meta.data() + meta.size());
  }
  dl->PopClipRect();
  dl->PopClipRect();
}

void drawDropInsertionBar(ImDrawList *dl, float bar_y, float min_x, float max_x,
                          float clip_min_y, float clip_max_y) {
  const float y = std::clamp(bar_y, clip_min_y + 4.0f, clip_max_y - 4.0f);
  const float x0 = min_x + 8.0f;
  const float x1 = std::max(x0 + 16.0f, max_x - 8.0f);
  const ImU32 accent = ImGui::ColorConvertFloat4ToU32(SC::INFO);
  const ImU32 dot_inner =
      ImGui::ColorConvertFloat4ToU32(SC::AccentButtonText(SC::INFO));

  dl->AddRectFilled(ImVec2(x0, y - 1.25f), ImVec2(x1, y + 1.25f), accent,
                    1.25f);
  dl->AddCircleFilled(ImVec2(x0, y), 3.75f, accent);
  dl->AddCircleFilled(ImVec2(x0, y), 1.4f, dot_inner);
  dl->AddCircleFilled(ImVec2(x1, y), 3.0f, accent);
}

void drawDragBubbleCard(const Domain::Item &item,
                        const TileStackRenderContext &ctx) {
  const Domain::ItemType *type = resolveItemType(item, ctx);
  std::array<char, 64> name_buf{};
  const std::string_view name = formatItemName(item, type, name_buf);
  constexpr const char *kSubtext = "Drop to reorder";

  float name_w = 0.0f;
  float sub_w = 0.0f;
  float name_h = 0.0f;
  float sub_h = 0.0f;
  {
    Typography::ScopedFont bold_f(Typography::Role::Body,
                                  Typography::Weight::Bold);
    const ImVec2 sz =
        ImGui::CalcTextSize(name.data(), name.data() + name.size());
    name_w = sz.x;
    name_h = sz.y;
  }
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    const ImVec2 sz = ImGui::CalcTextSize(kSubtext);
    sub_w = sz.x;
    sub_h = sz.y;
  }

  constexpr float kPadX = 10.0f;
  constexpr float kPadY = 8.0f;
  constexpr float kGap = 8.0f;
  constexpr float kRounding = 10.0f;
  const float card_w = std::clamp(
      kPadX * 2.0f + kIconBoxSize + kGap + std::max(name_w, sub_w) + 6.0f,
      176.0f, 270.0f);
  const float card_h = kPadY * 2.0f + kIconBoxSize;

  const ImVec2 mouse = ImGui::GetMousePos();
  ImVec2 pos(std::floor(mouse.x + 16.0f), std::floor(mouse.y - card_h * 0.5f));
  if (const ImGuiViewport *vp = ImGui::GetMainViewport()) {
    const float min_x = vp->WorkPos.x + 8.0f;
    const float min_y = vp->WorkPos.y + 8.0f;
    const float max_x =
        std::max(min_x, vp->WorkPos.x + vp->WorkSize.x - card_w - 8.0f);
    const float max_y =
        std::max(min_y, vp->WorkPos.y + vp->WorkSize.y - card_h - 8.0f);
    pos.x = std::clamp(pos.x, min_x, max_x);
    pos.y = std::clamp(pos.y, min_y, max_y);
  }
  const ImVec2 card_max(pos.x + card_w, pos.y + card_h);

  ImDrawList *dl = ImGui::GetForegroundDrawList();
  const bool light = SC::IsLightTheme();

  // Multi-layer theme-aware elevated shadow
  const float base_shadow_a = light ? 0.055f : 0.16f;
  for (int layer = 3; layer >= 1; --layer) {
    const float spread = static_cast<float>(layer) * 2.0f;
    const float offset_y = static_cast<float>(layer) * 1.8f;
    const float a =
        base_shadow_a * (1.25f - static_cast<float>(layer) * 0.25f);
    dl->AddRectFilled(
        ImVec2(pos.x - spread * 0.4f, pos.y + offset_y),
        ImVec2(card_max.x + spread * 0.4f,
               card_max.y + offset_y + spread * 0.5f),
        ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.0f, 0.0f, a)),
        kRounding + spread * 0.4f);
  }

  ImVec4 card_bg = SC::FieldTint(SC::INFO, light ? 0.08f : 0.14f);
  card_bg.w = 0.97f;
  ImVec4 card_border = SC::INFO;
  card_border.w = light ? 0.72f : 0.85f;
  dl->AddRectFilled(pos, card_max, ImGui::ColorConvertFloat4ToU32(card_bg),
                    kRounding);
  dl->AddRect(pos, card_max, ImGui::ColorConvertFloat4ToU32(card_border),
              kRounding, 1.5f);

  const ImVec2 icon_min(pos.x + kPadX, pos.y + kPadY);
  drawItemRowIcon(dl, item, type, icon_min, ctx, 1.0f);

  const float text_x = icon_min.x + kIconBoxSize + kGap;
  const float total_text_h = name_h + 2.0f + sub_h;
  const float text_y = std::floor(pos.y + (card_h - total_text_h) * 0.5f);

  dl->PushClipRect(ImVec2(text_x, pos.y + 2.0f),
                   ImVec2(card_max.x - kPadX, card_max.y - 2.0f), true);
  {
    Typography::ScopedFont bold_f(Typography::Role::Body,
                                  Typography::Weight::Bold);
    dl->AddText(ImVec2(text_x, text_y),
                ImGui::ColorConvertFloat4ToU32(SC::HeaderText()), name.data(),
                name.data() + name.size());
  }
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    dl->AddText(ImVec2(text_x, text_y + name_h + 2.0f),
                ImGui::ColorConvertFloat4ToU32(SC::MutedText()), kSubtext);
  }
  dl->PopClipRect();
}

} // namespace MapEditor::UI::Properties::TileStackVisuals
