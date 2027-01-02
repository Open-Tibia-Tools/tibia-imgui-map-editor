#include "Presentation/Overlays/Cards/MapCardHudPainter.h"

#include "Services/ViewSettings.h"
#include "UI/Core/Typography.h"
#include "UI/Widgets/PaletteTooltipPainter.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <imgui.h>
#include <string_view>

namespace MapEditor::Presentation {
namespace {

constexpr std::string_view kAllOnLabel = "All ON";
constexpr std::string_view kAllOffLabel = "All OFF";

[[nodiscard]] bool ptInRect(const glm::vec2 &p,
                            const UI::TooltipRectF &r) noexcept {
  return r.w > 0.0f && r.h > 0.0f && p.x >= r.x && p.x <= r.x + r.w &&
         p.y >= r.y && p.y <= r.y + r.h;
}

[[nodiscard]] std::string_view formatShortcutTag(std::array<char, 16> &buf,
                                                 uint8_t slot) noexcept {
  buf[0] = '[';
  buf[1] = 'Y';
  buf[2] = '+';
  auto [ptr, ec] =
      std::to_chars(buf.data() + 3, buf.data() + buf.size() - 1, slot);
  if (ec != std::errc{}) {
    return "[Y+?]";
  }
  *ptr++ = ']';
  return std::string_view(buf.data(), static_cast<size_t>(ptr - buf.data()));
}

[[nodiscard]] std::string_view formatPrefixPill(std::array<char, 16> &buf,
                                                uint8_t prefix) noexcept {
  buf[0] = '[';
  buf[1] = 'Y';
  buf[2] = '+';
  auto [ptr, ec] =
      std::to_chars(buf.data() + 3, buf.data() + buf.size() - 2, prefix);
  if (ec != std::errc{}) {
    return "[Y+_]";
  }
  *ptr++ = '_';
  *ptr++ = ']';
  return std::string_view(buf.data(), static_cast<size_t>(ptr - buf.data()));
}

void drawBevel1pxHud(ImDrawList *dl, float x0, float y0, float x1, float y1,
                     ImU32 tl, ImU32 br) {
  if (x1 <= x0 + 1.0f || y1 <= y0 + 1.0f) {
    return;
  }
  dl->AddRectFilled({x0, y0}, {x1, y0 + 1.0f}, tl, 0.0f);
  dl->AddRectFilled({x0, y0 + 1.0f}, {x0 + 1.0f, y1}, tl, 0.0f);
  dl->AddRectFilled({x0 + 1.0f, y1 - 1.0f}, {x1, y1}, br, 0.0f);
  dl->AddRectFilled({x1 - 1.0f, y0 + 1.0f}, {x1, y1 - 1.0f}, br, 0.0f);
}

void drawPill(ImDrawList *dl, const UI::TooltipRectF &rect, ImU32 bg,
              ImU32 border, ImU32 text_col, std::string_view text) {
  const float x0 = std::floor(rect.x), y0 = std::floor(rect.y);
  const float x1 = std::floor(rect.x + rect.w), y1 = std::floor(rect.y + rect.h);
  dl->AddRectFilled({x0, y0}, {x1, y1}, border, 0.0f);
  dl->AddRectFilled({x0 + 1.0f, y0 + 1.0f}, {x1 - 1.0f, y1 - 1.0f}, bg, 0.0f);
  const ImVec2 ts = ImGui::CalcTextSize(text.data(), text.data() + text.size());
  dl->AddText({std::floor(x0 + (x1 - x0 - ts.x) * 0.5f),
               std::floor(y0 + (y1 - y0 - ts.y) * 0.5f)},
              text_col, text.data(), text.data() + text.size());
}

[[nodiscard]] ImU32 brightenCol(ImU32 col, float amount) noexcept {
  const int r = static_cast<int>((col >> IM_COL32_R_SHIFT) & 0xFFu);
  const int g = static_cast<int>((col >> IM_COL32_G_SHIFT) & 0xFFu);
  const int b = static_cast<int>((col >> IM_COL32_B_SHIFT) & 0xFFu);
  const int a = static_cast<int>((col >> IM_COL32_A_SHIFT) & 0xFFu);
  auto lift = [amount](int c) noexcept {
    return std::clamp(static_cast<int>(std::round(c + (255 - c) * amount)), 0,
                      255);
  };
  return IM_COL32(lift(r), lift(g), lift(b), a);
}

} // namespace

MapCardHudHit MapCardHudLayout::hitTest(const glm::vec2 &pt) const noexcept {
  if (!visible) {
    return {};
  }
  if (ptInRect(pt, master_pill_rect)) {
    return {MapCardHudHitKind::MasterSwitch, 0u};
  }
  if (ptInRect(pt, enable_all_rect)) {
    return {MapCardHudHitKind::EnableAll, 0u};
  }
  if (ptInRect(pt, disable_all_rect)) {
    return {MapCardHudHitKind::DisableAll, 0u};
  }
  for (const auto &row : row_rects) {
    if (ptInRect(pt, row.rect)) {
      return {MapCardHudHitKind::SlotRow, row.slot};
    }
  }
  if (ptInRect(pt, card_rect)) {
    return {MapCardHudHitKind::Background, 0u};
  }
  return {};
}

void computeMapCardFilterHudLayout(
    const UI::TooltipRectF &viewport,
    std::span<const Core::Tooltips::MapCardSlotDescriptor> slots,
    const Services::ViewSettings & /*view_settings*/,
    const Core::Tooltips::MapCardChordHudState &hud_state, float dpi_scale,
    MapCardHudLayout &out_layout) {
  out_layout.clear();
  if (!hud_state.visible || viewport.w <= 0.0f || viewport.h <= 0.0f) {
    return;
  }

  MapCardHudMetrics m;
  m.scale = std::max(0.5f, dpi_scale);
  m.pad = std::round(8.0f * m.scale);
  const float margin = std::round(12.0f * m.scale);
  m.swatch_sz = std::round(9.0f * m.scale);
  m.col_gap = std::round(6.0f * m.scale);

  float title_w = 0.0f;
  {
    UI::Typography::ScopedFont body_font(UI::Typography::Role::Body);
    title_w = ImGui::CalcTextSize("Map Cards").x;
    m.title_h = ImGui::GetTextLineHeight();
  }

  std::array<char, 16> tag_buf{};
  std::array<char, 16> prefix_buf{};
  const std::string_view prefix_text =
      (hud_state.pending_prefix > 0u)
          ? formatPrefixPill(prefix_buf, hud_state.pending_prefix)
          : std::string_view{};

  float all_on_w = 0.0f;
  float all_off_w = 0.0f;
  {
    UI::Typography::ScopedFont small_font(UI::Typography::Role::Small);
    m.small_h = ImGui::GetTextLineHeight();
    m.master_pill_w =
        std::max(ImGui::CalcTextSize("[Y: ON]").x,
                 ImGui::CalcTextSize("[Y: OFF]").x) +
        10.0f * m.scale;
    if (!prefix_text.empty()) {
      m.prefix_pill_w =
          ImGui::CalcTextSize(prefix_text.data(),
                              prefix_text.data() + prefix_text.size())
              .x +
          10.0f * m.scale;
    }
    const float raw_state_w =
        std::max(ImGui::CalcTextSize("ON").x, ImGui::CalcTextSize("OFF").x);
    m.state_pill_w = std::ceil(raw_state_w + 10.0f * m.scale);
    all_on_w =
        std::ceil(ImGui::CalcTextSize(kAllOnLabel.data(),
                                      kAllOnLabel.data() + kAllOnLabel.size())
                      .x +
                  12.0f * m.scale);
    all_off_w =
        std::ceil(ImGui::CalcTextSize(kAllOffLabel.data(),
                                      kAllOffLabel.data() + kAllOffLabel.size())
                      .x +
                  12.0f * m.scale);
    for (const auto &desc : slots) {
      const std::string_view tag = formatShortcutTag(tag_buf, desc.slot);
      m.max_tag_w = std::max(
          m.max_tag_w,
          ImGui::CalcTextSize(tag.data(), tag.data() + tag.size()).x);
      m.max_label_w = std::max(
          m.max_label_w,
          ImGui::CalcTextSize(desc.label.data(),
                              desc.label.data() + desc.label.size())
              .x);
    }
  }

  m.pill_h = std::ceil(m.small_h + 4.0f * m.scale);
  m.header_h = std::max(m.title_h, m.pill_h);
  m.action_h = std::ceil(m.small_h + 6.0f * m.scale);
  m.row_h = std::max(m.small_h + 6.0f * m.scale, m.swatch_sz + 8.0f * m.scale);

  const float header_w =
      title_w + 10.0f * m.scale + m.master_pill_w +
      ((m.prefix_pill_w > 0.0f) ? (m.prefix_pill_w + 4.0f * m.scale) : 0.0f);
  const float actions_w = all_on_w + m.col_gap + all_off_w;
  const float body_row_w = m.swatch_sz + m.col_gap + m.max_tag_w + m.col_gap +
                           m.max_label_w + 12.0f * m.scale + m.state_pill_w;
  const float inner_w = std::max({header_w, actions_w, body_row_w});
  const float card_w = std::ceil(inner_w + m.pad * 2.0f);

  const float divider_y_rel = m.pad + m.header_h + 5.0f * m.scale;
  const float action_y_rel = divider_y_rel + 5.0f * m.scale;
  const float rows_divider_rel = action_y_rel + m.action_h + 5.0f * m.scale;
  const float rows_start_rel = rows_divider_rel + 4.0f * m.scale;
  const float raw_card_h = std::ceil(
      rows_start_rel + static_cast<float>(slots.size()) * m.row_h + m.pad);
  const float max_card_h =
      std::max(m.header_h + m.pad * 2.0f, viewport.h - margin * 2.0f);
  const float card_h = std::min(raw_card_h, max_card_h);

  const float x0 = std::floor(viewport.x + viewport.w - card_w - margin);
  const float y0 = std::floor(viewport.y + margin);
  const float x1 = x0 + card_w;
  const float y1 = y0 + card_h;

  m.header_divider_y = std::floor(y0 + divider_y_rel);
  m.rows_divider_y = std::floor(y0 + rows_divider_rel);

  out_layout.visible = true;
  out_layout.card_rect = {x0, y0, card_w, card_h};
  out_layout.master_pill_rect = {
      std::floor(x1 - m.pad - m.master_pill_w),
      std::floor(y0 + m.pad + (m.header_h - m.pill_h) * 0.5f),
      m.master_pill_w,
      m.pill_h,
  };

  const float btn_w = std::floor((inner_w - m.col_gap) * 0.5f);
  const float action_y = std::floor(y0 + action_y_rel);
  if (action_y + m.action_h <= y1 - m.pad + 1.0f) {
    out_layout.enable_all_rect = {std::floor(x0 + m.pad), action_y, btn_w,
                                  m.action_h};
    out_layout.disable_all_rect = {std::floor(x1 - m.pad - btn_w), action_y,
                                   btn_w, m.action_h};
  }

  float row_y = std::floor(y0 + rows_start_rel);
  out_layout.row_rects.reserve(slots.size());
  for (const auto &desc : slots) {
    if (row_y + m.row_h > y1 - m.pad + 1.0f) {
      break;
    }
    out_layout.row_rects.push_back(MapCardHudRowRect{
        .slot = desc.slot,
        .rect = {std::floor(x0 + m.pad - 2.0f * m.scale), std::floor(row_y),
                 std::floor(inner_w + 4.0f * m.scale), std::floor(m.row_h)},
    });
    row_y += m.row_h;
  }
  out_layout.metrics = m;
}

void renderMapCardFilterHud(
    ImDrawList *dl, const MapCardHudLayout &layout,
    std::span<const Core::Tooltips::MapCardSlotDescriptor> slots,
    const Services::ViewSettings &view_settings,
    const Core::Tooltips::MapCardChordHudState &hud_state,
    const glm::vec2 &mouse_pos, bool canvas_hovered, bool is_light_theme,
    float /*dpi_scale*/) {
  if (!dl || !layout.visible) {
    return;
  }

  const MapCardHudMetrics &m = layout.metrics;
  const float s = m.scale;
  const UI::TooltipPaintPalette p =
      UI::resolveTooltipPaintPalette(is_light_theme);
  const ImU32 accent = UI::getTooltipAccentColor(
      Core::Tooltips::TooltipCardAccent::Waypoint, is_light_theme);
  const ImU32 on_bg = is_light_theme ? IM_COL32(28, 122, 68, 255)
                                     : IM_COL32(34, 118, 68, 255);
  const ImU32 on_border = is_light_theme ? IM_COL32(20, 92, 50, 255)
                                         : IM_COL32(96, 196, 142, 255);
  const ImU32 off_bg = is_light_theme ? IM_COL32(158, 42, 50, 255)
                                      : IM_COL32(118, 36, 42, 255);
  const ImU32 off_border = is_light_theme ? IM_COL32(118, 24, 30, 255)
                                          : IM_COL32(215, 102, 108, 255);
  const ImU32 muted_pill_bg = is_light_theme ? IM_COL32(180, 182, 188, 220)
                                             : IM_COL32(62, 64, 70, 220);
  const ImU32 muted_pill_border = is_light_theme ? IM_COL32(138, 140, 148, 255)
                                                 : IM_COL32(98, 102, 110, 255);
  const ImU32 muted_text = is_light_theme ? IM_COL32(96, 98, 104, 255)
                                          : IM_COL32(150, 154, 162, 220);
  const ImU32 prefix_bg = is_light_theme ? IM_COL32(154, 92, 0, 255)
                                         : IM_COL32(148, 94, 0, 255);
  const ImU32 prefix_border = is_light_theme ? IM_COL32(112, 64, 0, 255)
                                             : IM_COL32(240, 185, 64, 255);
  const ImU32 highlight_row = is_light_theme ? IM_COL32(0, 108, 198, 38)
                                             : IM_COL32(64, 156, 255, 48);
  const ImU32 hover_row = is_light_theme ? IM_COL32(0, 0, 0, 22)
                                         : IM_COL32(255, 255, 255, 26);

  const MapCardHudHit hover =
      canvas_hovered ? layout.hitTest(mouse_pos) : MapCardHudHit{};
  const bool master_on = view_settings.show_tooltips;

  const float x0 = layout.card_rect.x;
  const float y0 = layout.card_rect.y;
  const float x1 = x0 + layout.card_rect.w;
  const float y1 = y0 + layout.card_rect.h;

  dl->PushClipRect({x0 - 3.0f * s, y0 - 3.0f * s},
                   {x1 + 4.0f * s, y1 + 4.0f * s}, true);

  // Subtle drop shadow + exact 3-layer RPG beveled chrome.
  dl->AddRectFilled({x0 + 2.0f * s, y0 + 2.0f * s},
                    {x1 + 2.0f * s, y1 + 2.0f * s}, IM_COL32(0, 0, 0, 88),
                    0.0f);
  dl->AddRectFilled({x0, y0}, {x1, y1}, p.windowOutline, 0.0f);
  dl->AddRectFilled({x0 + 1.0f, y0 + 1.0f}, {x1 - 1.0f, y1 - 1.0f}, accent,
                    0.0f);
  dl->AddRectFilled({x0 + 2.0f, y0 + 2.0f}, {x1 - 2.0f, y1 - 2.0f}, p.windowBg,
                    0.0f);
  drawBevel1pxHud(dl, x0 + 2.0f, y0 + 2.0f, x1 - 2.0f, y1 - 2.0f,
                  p.windowBevelDark, p.windowBevelLight);

  {
    UI::Typography::ScopedFont body_font(UI::Typography::Role::Body);
    dl->AddText({std::floor(x0 + m.pad),
                 std::floor(y0 + m.pad + (m.header_h - m.title_h) * 0.5f)},
                p.titleText, "Map Cards");
  }

  std::array<char, 16> tag_buf{};
  std::array<char, 16> prefix_buf{};
  const std::string_view master_text = master_on ? "[Y: ON]" : "[Y: OFF]";
  const std::string_view prefix_text =
      (hud_state.pending_prefix > 0u)
          ? formatPrefixPill(prefix_buf, hud_state.pending_prefix)
          : std::string_view{};

  {
    UI::Typography::ScopedFont small_font(UI::Typography::Role::Small);

    const bool hov_master = (hover.kind == MapCardHudHitKind::MasterSwitch);
    const ImU32 m_bg = master_on ? on_bg : off_bg;
    const ImU32 m_bd = master_on ? on_border : off_border;
    drawPill(dl, layout.master_pill_rect,
             hov_master ? brightenCol(m_bg, 0.18f) : m_bg,
             hov_master ? brightenCol(m_bd, 0.25f) : m_bd,
             IM_COL32(255, 255, 255, 255), master_text);

    if (!prefix_text.empty()) {
      const UI::TooltipRectF pr{
          std::floor(layout.master_pill_rect.x - 4.0f * s - m.prefix_pill_w),
          layout.master_pill_rect.y, m.prefix_pill_w, m.pill_h};
      drawPill(dl, pr, prefix_bg, prefix_border, IM_COL32(255, 255, 255, 255),
               prefix_text);
    }

    const float gy = m.header_divider_y;
    dl->AddRectFilled({x0 + m.pad, gy - 1.0f}, {x1 - m.pad, gy}, p.dividerDark,
                      0.0f);
    dl->AddRectFilled({x0 + m.pad, gy}, {x1 - m.pad, gy + 1.0f}, p.dividerLight,
                      0.0f);

    if (layout.enable_all_rect.w > 0.0f && layout.disable_all_rect.w > 0.0f) {
      const bool hov_on = (hover.kind == MapCardHudHitKind::EnableAll);
      const bool hov_off = (hover.kind == MapCardHudHitKind::DisableAll);
      const ImU32 btn_bg = is_light_theme ? IM_COL32(226, 228, 232, 255)
                                          : IM_COL32(46, 50, 58, 255);
      const ImU32 btn_bd = is_light_theme ? IM_COL32(152, 156, 166, 255)
                                          : IM_COL32(94, 100, 112, 255);
      drawPill(dl, layout.enable_all_rect,
               hov_on ? brightenCol(on_bg, 0.14f) : btn_bg,
               hov_on ? on_border : btn_bd,
               hov_on ? IM_COL32(255, 255, 255, 255) : p.bodyText, kAllOnLabel);
      drawPill(dl, layout.disable_all_rect,
               hov_off ? brightenCol(off_bg, 0.14f) : btn_bg,
               hov_off ? off_border : btn_bd,
               hov_off ? IM_COL32(255, 255, 255, 255) : p.bodyText,
               kAllOffLabel);

      const float ry = m.rows_divider_y;
      dl->AddRectFilled({x0 + m.pad, ry - 1.0f}, {x1 - m.pad, ry},
                        p.dividerDark, 0.0f);
      dl->AddRectFilled({x0 + m.pad, ry}, {x1 - m.pad, ry + 1.0f},
                        p.dividerLight, 0.0f);
    }

    const size_t row_count = std::min(slots.size(), layout.row_rects.size());
    for (size_t i = 0u; i < row_count; ++i) {
      const auto &desc = slots[i];
      const UI::TooltipRectF &rr = layout.row_rects[i].rect;
      const bool slot_on =
          view_settings.map_card_filters.isSlotEnabled(desc.slot);
      const bool is_last = (desc.slot == hud_state.last_toggled_slot);
      const bool is_hov =
          (hover.kind == MapCardHudHitKind::SlotRow && hover.slot == desc.slot);

      if (is_last) {
        dl->AddRectFilled({rr.x, rr.y}, {rr.x + rr.w, rr.y + rr.h},
                          highlight_row, 0.0f);
      }
      if (is_hov) {
        dl->AddRectFilled({rr.x, rr.y}, {rr.x + rr.w, rr.y + rr.h}, hover_row,
                          0.0f);
      }

      const ImU32 sw_col =
          UI::getTooltipAccentColor(desc.accent, is_light_theme);
      const float sx0 = std::floor(x0 + m.pad);
      const float sy0 = std::floor(rr.y + (rr.h - m.swatch_sz) * 0.5f);
      dl->AddRectFilled({sx0, sy0}, {sx0 + m.swatch_sz, sy0 + m.swatch_sz},
                        master_on ? sw_col : IM_COL32(110, 112, 118, 180),
                        0.0f);
      drawBevel1pxHud(dl, sx0, sy0, sx0 + m.swatch_sz, sy0 + m.swatch_sz,
                      p.slotBevelLight, p.slotBevelDark);

      const float text_y = std::floor(rr.y + (rr.h - m.small_h) * 0.5f);
      const std::string_view tag = formatShortcutTag(tag_buf, desc.slot);
      const ImU32 tag_col = master_on ? p.subtitleText : muted_text;
      const ImU32 lbl_col =
          master_on ? (slot_on ? p.bodyText : p.subtitleText) : muted_text;
      dl->AddText({sx0 + m.swatch_sz + m.col_gap, text_y}, tag_col, tag.data(),
                  tag.data() + tag.size());
      dl->AddText({sx0 + m.swatch_sz + m.col_gap + m.max_tag_w + m.col_gap,
                   text_y},
                  lbl_col, desc.label.data(), desc.label.data() + desc.label.size());

      const float st_h = std::ceil(m.small_h + 2.0f * s);
      const UI::TooltipRectF st_rect{
          std::floor(x1 - m.pad - m.state_pill_w),
          std::floor(rr.y + (rr.h - st_h) * 0.5f),
          m.state_pill_w,
          st_h,
      };
      const ImU32 st_bg = master_on ? (slot_on ? on_bg : off_bg) : muted_pill_bg;
      const ImU32 st_bd =
          master_on ? (slot_on ? on_border : off_border) : muted_pill_border;
      const ImU32 st_fg =
          master_on ? IM_COL32(255, 255, 255, 255) : muted_text;
      drawPill(dl, st_rect, is_hov ? brightenCol(st_bg, 0.16f) : st_bg,
               is_hov ? brightenCol(st_bd, 0.22f) : st_bd, st_fg,
               slot_on ? "ON" : "OFF");
    }
  }

  dl->PopClipRect();
}

bool applyMapCardHudClick(const MapCardHudLayout &layout, const glm::vec2 &pt,
                          Services::ViewSettings &view_settings,
                          uint8_t &out_slot) noexcept {
  out_slot = 0u;
  const MapCardHudHit hit = layout.hitTest(pt);
  switch (hit.kind) {
  case MapCardHudHitKind::MasterSwitch:
    view_settings.show_tooltips = !view_settings.show_tooltips;
    return true;
  case MapCardHudHitKind::EnableAll:
    view_settings.map_card_filters.setAll(true);
    view_settings.show_tooltips = true;
    return true;
  case MapCardHudHitKind::DisableAll:
    view_settings.map_card_filters.setAll(false);
    return true;
  case MapCardHudHitKind::SlotRow: {
    const bool en = view_settings.map_card_filters.toggleSlot(hit.slot);
    if (en && !view_settings.show_tooltips) {
      view_settings.show_tooltips = true;
    }
    out_slot = hit.slot;
    return true;
  }
  case MapCardHudHitKind::Background:
    return true;
  case MapCardHudHitKind::None:
    return false;
  }
  return false;
}

} // namespace MapEditor::Presentation
