#include "UI/Widgets/Search/SearchResultCardRenderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <string_view>

#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Typography.h"
#include "UI/Widgets/PaletteSlotRenderer.h"

namespace MapEditor::UI::Widgets::Search {
namespace {

using Domain::Search::GroupKeyKind;
using Domain::Search::SearchResultEntry;
using Domain::Search::SearchResultGroup;
using Domain::Search::SearchResultKind;

constexpr std::string_view kAsciiEllipsis = "...";
constexpr float kTokenGap = 10.0f;
constexpr size_t kMaxInlineTextPreview = 48;
constexpr size_t kMaxTooltipTextPreview = 120;

[[nodiscard]] float measureTextWidth(std::string_view sv) {
  return sv.empty() ? 0.0f : ImGui::CalcTextSize(sv.data(), sv.data() + sv.size()).x;
}

[[nodiscard]] size_t utf8PrevBoundary(std::string_view s, size_t idx) noexcept {
  idx = std::min(idx, s.size());
  while (idx > 0 && (static_cast<unsigned char>(s[idx]) & 0xC0u) == 0x80u) --idx;
  return idx;
}

[[nodiscard]] std::string_view ellipsizeToBuffer(std::string_view text, float max_w,
                                                 char *buf, size_t cap) {
  if (text.empty() || cap == 0 || max_w <= 0.0f) return {};
  if (measureTextWidth(text) <= max_w) return text;
  const float ell_w = measureTextWidth(kAsciiEllipsis);
  if (ell_w >= max_w || cap <= kAsciiEllipsis.size() + 1) return kAsciiEllipsis;
  const float budget = max_w - ell_w;
  size_t lo = 0, hi = std::min(text.size(), cap - kAsciiEllipsis.size() - 1);
  while (lo < hi) {
    const size_t mid = lo + (hi - lo + 1) / 2;
    size_t safe = utf8PrevBoundary(text, mid);
    if (safe <= lo) {
      safe = mid;
      while (safe < hi && (static_cast<unsigned char>(text[safe]) & 0xC0u) == 0x80u) ++safe;
      if (safe > hi || measureTextWidth(text.substr(0, safe)) > budget) break;
      lo = safe;
      continue;
    }
    if (measureTextWidth(text.substr(0, safe)) <= budget) lo = safe;
    else hi = safe - 1;
  }
  const size_t keep = utf8PrevBoundary(text, lo);
  if (keep > 0) std::memcpy(buf, text.data(), keep);
  std::memcpy(buf + keep, kAsciiEllipsis.data(), kAsciiEllipsis.size());
  const size_t total = keep + kAsciiEllipsis.size();
  buf[total] = '\0';
  return std::string_view(buf, total);
}

[[nodiscard]] std::string_view sanitizeTextPreview(std::string_view src, char *buf,
                                                   size_t cap, size_t max_chars) noexcept {
  if (src.empty() || cap <= 1) return {};
  const size_t limit = std::min(max_chars, cap - 1);
  size_t out = 0;
  bool truncated = false;
  for (char c : src) {
    if (c == '\r' || c == '\n' || c == '\t') c = ' ';
    else if (static_cast<unsigned char>(c) < 0x20u) continue;
    if (out >= limit) { truncated = true; break; }
    buf[out++] = c;
  }
  if (truncated && limit > kAsciiEllipsis.size()) {
    const size_t keep = utf8PrevBoundary(std::string_view(buf, out), limit - kAsciiEllipsis.size());
    std::memcpy(buf + keep, kAsciiEllipsis.data(), kAsciiEllipsis.size());
    out = keep + kAsciiEllipsis.size();
  }
  buf[out] = '\0';
  return std::string_view(buf, out);
}

[[nodiscard]] constexpr float indexColumnWidth(size_t total_count) noexcept {
  return total_count >= 1000 ? 40.0f : (total_count >= 100 ? 32.0f : 24.0f);
}

[[nodiscard]] bool isPointInCardRect(ImVec2 pt, ImVec2 rmin, ImVec2 rmax) noexcept {
  return pt.x >= rmin.x && pt.x < rmax.x && pt.y >= rmin.y && pt.y < rmax.y;
}

[[nodiscard]] CardInteraction captureCardInteraction(ImVec2 card_min, ImVec2 card_size,
                                                     const char *button_id) {
  ImGui::SetCursorScreenPos(card_min);
  ImGui::InvisibleButton(button_id, card_size);
  const bool hovered = ImGui::IsItemHovered();
  return {.clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left),
          .double_clicked = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left),
          .right_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Right),
          .hovered = hovered};
}

void drawChevronTriangle(ImDrawList *dl, float cx, float cy, bool expanded, ImU32 color) {
  if (expanded) {
    dl->AddTriangleFilled(ImVec2(cx - 4.0f, cy - 2.0f), ImVec2(cx + 4.0f, cy - 2.0f),
                          ImVec2(cx, cy + 3.0f), color);
  } else {
    dl->AddTriangleFilled(ImVec2(cx - 2.0f, cy - 4.0f), ImVec2(cx + 3.0f, cy),
                          ImVec2(cx - 2.0f, cy + 4.0f), color);
  }
}

void drawAttributeTokens(ImDrawList *dl, float start_x, float y, float right_x,
                         const SearchResultEntry &entry,
                         const SearchTokenColors &tokens) {
  struct AttributeToken { std::string_view text; ImU32 color = 0; };
  std::array<AttributeToken, 7> tokens_out{};
  std::array<std::array<char, 96>, 7> storage{};
  size_t count = 0;
  const bool removed = entry.is_removed;

  auto tokenCol = [&](ImU32 live_col) noexcept {
    return removed ? tokens.meta_muted : live_col;
  };
  auto pushFmt = [&](ImU32 col, auto &&fn) {
    if (count >= tokens_out.size()) return;
    auto &buf = storage[count];
    char *end = fn(buf.data(), buf.size() - 1);
    *end = '\0';
    tokens_out[count++] = {std::string_view(buf.data(), static_cast<size_t>(end - buf.data())), col};
  };

  if (removed) {
    tokens_out[count++] = {"[Removed]", tokens.missing_ground};
  }

  if (entry.kind == SearchResultKind::Teleport) {
    const Domain::Position d = entry.teleport_destination.value_or(Domain::Position(0, 0, 0));
    pushFmt(tokenCol(tokens.teleport), [&](char *p, size_t n) {
      return std::format_to_n(p, n, "Dest: [{}, {}, {}]", d.x, d.y, d.z).out;
    });
  } else if (entry.kind == SearchResultKind::Creature) {
    tokens_out[count++] = {entry.subtitle.empty() ? std::string_view("Creature")
                                                  : std::string_view(entry.subtitle),
                           tokenCol(tokens.creature_meta)};
  } else if (entry.kind == SearchResultKind::MissingGround) {
    tokens_out[count++] = {entry.subtitle.empty() ? std::string_view("Missing Ground")
                                                  : std::string_view(entry.subtitle),
                           tokenCol(tokens.missing_ground)};
  } else if (entry.kind == SearchResultKind::Pickupable) {
    tokens_out[count++] = {"Pickupable", tokenCol(tokens.pickupable)};
  }

  if (entry.unique_id > 0) {
    pushFmt(tokenCol(tokens.unique_id), [&](char *p, size_t n) {
      return std::format_to_n(p, n, "UID: {}", entry.unique_id).out;
    });
  }
  if (entry.action_id > 0) {
    pushFmt(tokenCol(tokens.action_id), [&](char *p, size_t n) {
      return std::format_to_n(p, n, "AID: {}", entry.action_id).out;
    });
  }
  if (!entry.text.empty()) {
    std::array<char, 64> pbuf{};
    const auto preview = sanitizeTextPreview(entry.text, pbuf.data(), pbuf.size(), kMaxInlineTextPreview);
    pushFmt(tokenCol(tokens.text_value), [&](char *p, size_t n) {
      return std::format_to_n(p, n, "Text: \"{}\"", preview).out;
    });
  }
  if (entry.is_in_container) {
    const std::string_view parent = entry.parent_container_name.empty()
                                        ? std::string_view("container")
                                        : std::string_view(entry.parent_container_name);
    pushFmt(tokenCol(tokens.contained_in), [&](char *p, size_t n) {
      return std::format_to_n(p, n, "Inside {}", parent).out;
    });
  }
  if (count == 0 || (removed && count == 1)) {
    tokens_out[count++] = {entry.kind == SearchResultKind::Container
                               ? std::string_view("Container Instance")
                               : std::string_view("Item Instance"),
                           tokens.meta_muted};
  }

  float cur_x = std::floor(start_x);
  const float py = std::floor(y);
  for (size_t i = 0; i < count && cur_x < right_x; ++i) {
    dl->AddText(ImVec2(cur_x, py), tokens_out[i].color, tokens_out[i].text.data(),
                tokens_out[i].text.data() + tokens_out[i].text.size());
    cur_x = std::floor(cur_x + measureTextWidth(tokens_out[i].text) + kTokenGap);
  }
}

void drawTwoLineTextBlock(ImDrawList *dl, float content_x, float right_x, float block_top,
                          float block_bottom, const SearchResultEntry &entry,
                          const SearchTokenColors &tokens) {
  if (right_x <= content_x + 4.0f || block_bottom <= block_top + 4.0f) return;
  const float block_h = block_bottom - block_top;
  float body_h = 15.0f, small_h = 13.0f;
  { Typography::ScopedFont f(Typography::Role::Body); body_h = ImGui::GetTextLineHeight(); }
  { Typography::ScopedFont f(Typography::Role::Small); small_h = ImGui::GetTextLineHeight(); }

  const bool compact = (body_h + small_h + 1.0f > block_h);
  const float l1_h = compact ? small_h : body_h;
  const float gap = (l1_h + small_h + 2.0f <= block_h) ? 2.0f : 1.0f;
  const float l1_y = std::floor(block_top + std::max(0.0f, (block_h - (l1_h + small_h + gap)) * 0.5f));
  const float l2_y = std::floor(l1_y + l1_h + gap);

  dl->PushClipRect(ImVec2(content_x, block_top), ImVec2(right_x, block_bottom), true);
  {
    Typography::ScopedFont f(compact ? Typography::Role::Small : Typography::Role::Body);
    drawAttributeTokens(dl, content_x, l1_y, right_x, entry, tokens);
  }
  {
    Typography::ScopedFont f(Typography::Role::Small);
    std::array<char, 48> pbuf{};
    const auto res = std::format_to_n(pbuf.data(), pbuf.size() - 1, "Position: [{}, {}, {}]",
                                      entry.position.x, entry.position.y, entry.position.z);
    *res.out = '\0';
    dl->AddText(ImVec2(std::floor(content_x), l2_y), tokens.meta_muted, pbuf.data(), res.out);
  }
  dl->PopClipRect();
}

void renderChildSummaryTooltip(size_t display_index, const SearchResultEntry &entry) {
  std::array<char, 256> line{};
  auto emit = [&](char *end) { *end = '\0'; ImGui::TextUnformatted(line.data(), end); };
  ImGui::BeginTooltip();
  if (entry.is_removed) {
    ImGui::TextUnformatted("[Removed from map]");
  }
  emit(std::format_to_n(line.data(), line.size() - 1, "#{} | Pos: [{}, {}, {}]", display_index,
                        entry.position.x, entry.position.y, entry.position.z).out);
  if (entry.kind == SearchResultKind::Teleport) {
    const Domain::Position d = entry.teleport_destination.value_or(Domain::Position(0, 0, 0));
    emit(std::format_to_n(line.data(), line.size() - 1, "Dest: [{}, {}, {}]", d.x, d.y, d.z).out);
  } else if (!entry.subtitle.empty()) {
    ImGui::TextUnformatted(entry.subtitle.data(), entry.subtitle.data() + entry.subtitle.size());
  }
  if (entry.unique_id > 0 && entry.action_id > 0) {
    emit(std::format_to_n(line.data(), line.size() - 1, "UID: {} | AID: {}", entry.unique_id, entry.action_id).out);
  } else if (entry.unique_id > 0) {
    emit(std::format_to_n(line.data(), line.size() - 1, "UID: {}", entry.unique_id).out);
  } else if (entry.action_id > 0) {
    emit(std::format_to_n(line.data(), line.size() - 1, "AID: {}", entry.action_id).out);
  }
  if (!entry.text.empty()) {
    std::array<char, 144> pbuf{};
    const auto preview = sanitizeTextPreview(entry.text, pbuf.data(), pbuf.size(), kMaxTooltipTextPreview);
    emit(std::format_to_n(line.data(), line.size() - 1, "Text: \"{}\"", preview).out);
  }
  if (entry.is_in_container) {
    const std::string_view parent = entry.parent_container_name.empty()
                                        ? std::string_view("container")
                                        : std::string_view(entry.parent_container_name);
    emit(std::format_to_n(line.data(), line.size() - 1, "Inside {}", parent).out);
  }
  ImGui::EndTooltip();
}

struct ChildCardFrame {
  ImVec2 card_min{};
  ImVec2 card_max{};
  ImVec2 slot_min{};
  ImVec2 slot_max{};
  PaletteSlotColors colors{};
  SearchTokenColors tokens{};
  CardInteraction hit{};
};

// Must be called within an active ImGui::PushID(spec.id) scope after verifying
// valid rect bounds.
[[nodiscard]] ChildCardFrame drawChildCardFrame(ImDrawList *dl, ImVec2 card_min, ImVec2 card_max,
                                                const ChildCardSpec &spec,
                                                const SearchVisualContext &ctx,
                                                const char *button_id) {
  ChildCardFrame out{};
  out.card_min = card_min;
  out.card_max = card_max;
  const float card_w = card_max.x - card_min.x, card_h = card_max.y - card_min.y;
  out.colors = resolveSearchSlotColors(ctx);
  out.tokens = resolveSearchTokenColors(out.colors.isLightTheme);
  out.hit = captureCardInteraction(card_min, ImVec2(card_w, card_h), button_id);
  drawSpriteSlotChrome(dl, card_min, card_max,
                       {.selected = spec.selected, .hovered = out.hit.hovered},
                       &out.colors);

  std::array<char, 24> idx_buf{};
  const auto res = std::format_to_n(idx_buf.data(), idx_buf.size() - 1, "#{}", spec.display_index);
  *res.out = '\0';
  const std::string_view idx_sv(idx_buf.data(), static_cast<size_t>(res.out - idx_buf.data()));
  float idx_col_w = indexColumnWidth(spec.total_entries);
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const float tw = measureTextWidth(idx_sv);
    idx_col_w = std::max(idx_col_w, tw);
    const float ix = std::floor(card_min.x + 6.0f + idx_col_w - tw);
    const float iy = std::floor(card_min.y + (card_h - ImGui::GetTextLineHeight()) * 0.5f);
    dl->AddText(ImVec2(ix, iy), out.tokens.meta_muted, idx_sv.data(), idx_sv.data() + idx_sv.size());
  }

  const float slot_x = std::floor(card_min.x + 6.0f + idx_col_w + 6.0f);
  const float slot_y = std::floor(card_min.y + (card_h - kCardIconSize) * 0.5f);
  out.slot_min = ImVec2(slot_x, slot_y);
  out.slot_max = ImVec2(slot_x + kCardIconSize, slot_y + kCardIconSize);
  return out;
}

} // namespace

Services::Search::RowHeights computeSearchRowHeights() {
  Services::Search::RowHeights h{.group_header = kGroupHeaderHeight,
                                 .normal_child = kNormalChildHeight,
                                 .container_child = kContainerChildHeight,
                                 .card_spacing = kCardSpacing,
                                 .padding = kCardPadding};
  if (!ImGui::GetCurrentContext()) return h;
  float body_h = 15.0f, small_h = 13.0f;
  { Typography::ScopedFont f(Typography::Role::Body); body_h = ImGui::GetTextLineHeight(); }
  { Typography::ScopedFont f(Typography::Role::Small); small_h = ImGui::GetTextLineHeight(); }
  const float two_line = body_h + small_h + 2.0f;
  h.group_header = std::max(kGroupHeaderHeight, std::ceil(body_h + 10.0f));
  h.normal_child = std::max(kNormalChildHeight, std::ceil(two_line + 10.0f));
  h.container_child = std::max(kContainerChildHeight,
                               std::ceil(4.0f + kCardIconSize + 3.0f + two_line + 6.0f));
  return h;
}

CardInteraction renderGroupHeader(ImDrawList *draw_list, const GroupHeaderSpec &spec,
                                  const SearchVisualContext &ctx) {
  if (!draw_list || !spec.group || !ImGui::GetCurrentContext()) return {};
  const ImVec2 card_min(std::floor(spec.row_min.x), std::floor(spec.row_min.y));
  const ImVec2 card_max(std::floor(spec.row_max.x), std::floor(spec.row_max.y));
  const float card_w = card_max.x - card_min.x, card_h = card_max.y - card_min.y;
  if (card_w <= 8.0f || card_h <= 8.0f) return {};

  const PaletteSlotColors colors = resolveSearchSlotColors(ctx);
  const SearchTokenColors tokens = resolveSearchTokenColors(colors.isLightTheme);
  ImGui::PushID(spec.id);
  const CardInteraction hit = captureCardInteraction(card_min, ImVec2(card_w, card_h), "##hdr");
  drawSpriteSlotChrome(draw_list, card_min, card_max,
                       {.selected = spec.selected, .hovered = hit.hovered},
                       &colors);
  drawChevronTriangle(draw_list, card_min.x + 11.0f, std::floor(card_min.y + card_h * 0.5f),
                      spec.expanded, (hit.hovered || spec.selected) ? colors.textPrimary : tokens.meta_muted);

  float cursor_x = card_min.x + 20.0f;
  {
    std::array<char, 24> idx_buf{};
    const auto res = std::format_to_n(idx_buf.data(), idx_buf.size() - 1, "#{}", spec.display_index);
    *res.out = '\0';
    const std::string_view idx_sv(idx_buf.data(), static_cast<size_t>(res.out - idx_buf.data()));
    Typography::ScopedFont small_font(Typography::Role::Small);
    const float idx_w = std::max(26.0f, measureTextWidth(idx_sv));
    const float idx_y = std::floor(card_min.y + (card_h - ImGui::GetTextLineHeight()) * 0.5f);
    draw_list->AddText(ImVec2(cursor_x, idx_y), tokens.meta_muted, idx_sv.data(), idx_sv.data() + idx_sv.size());
    cursor_x = std::floor(cursor_x + idx_w + 6.0f);
  }

  const float icon_y = std::floor(card_min.y + (card_h - kCardIconSize) * 0.5f);
  const ImVec2 icon_min(cursor_x, icon_y), icon_max(cursor_x + kCardIconSize, icon_y + kCardIconSize);
  const auto &group = *spec.group;
  if (group.usesMissingGroundBadge()) {
    drawMissingGroundBadge(draw_list, icon_min, icon_max, group.key_kind == GroupKeyKind::MissingGroundSpawns);
  } else if (group.isCreatureGroup()) {
    drawCreatureSpriteInSlot(draw_list, icon_min, icon_max, group.creature_name,
                             group.creature_outfit, group.is_npc, ctx, hit.hovered);
  } else {
    drawItemSpriteInSlot(draw_list, icon_min, icon_max, group.item_id, group.subtype, ctx, hit.hovered);
  }

  float right_x = card_max.x - 8.0f;
  const float title_x = icon_max.x + 8.0f;
  const size_t shown = spec.match_count > 0 ? spec.match_count : group.entries.size();
  {
    std::array<char, 48> cnt_buf{};
    const auto res = std::format_to_n(cnt_buf.data(), cnt_buf.size() - 1, "({} {})",
                                      shown, shown == 1 ? "match" : "matches");
    *res.out = '\0';
    const std::string_view cnt_sv(cnt_buf.data(), static_cast<size_t>(res.out - cnt_buf.data()));
    Typography::ScopedFont small_font(Typography::Role::Small);
    const float badge_w = measureTextWidth(cnt_sv);
    if (right_x - title_x > badge_w + 20.0f) {
      const float bx = std::floor(right_x - badge_w);
      const float by = std::floor(card_min.y + (card_h - ImGui::GetTextLineHeight()) * 0.5f);
      draw_list->AddText(ImVec2(bx, by), tokens.meta_muted, cnt_sv.data(), cnt_sv.data() + cnt_sv.size());
      right_x = bx - 8.0f;
    }
  }

  if (right_x > title_x + 4.0f && !group.title.empty()) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    std::array<char, 256> title_buf{};
    const auto fitted = ellipsizeToBuffer(group.title, right_x - title_x, title_buf.data(), title_buf.size());
    if (!fitted.empty()) {
      const float ty = std::floor(card_min.y + (card_h - ImGui::GetTextLineHeight()) * 0.5f);
      draw_list->PushClipRect(ImVec2(title_x, card_min.y + 1.0f), ImVec2(right_x, card_max.y - 1.0f), true);
      draw_list->AddText(ImVec2(title_x, ty), colors.textPrimary, fitted.data(), fitted.data() + fitted.size());
      draw_list->PopClipRect();
    }
  }

  if (hit.hovered) {
    std::array<char, 256> tip{};
    char *end = (group.key_kind == GroupKeyKind::ServerItemId && group.item_id > 0)
                    ? std::format_to_n(tip.data(), tip.size() - 1, "{} (SID: {}) - {} {}",
                                       group.title, group.item_id, shown,
                                       shown == 1 ? "match" : "matches").out
                    : std::format_to_n(tip.data(), tip.size() - 1, "{} ({} {})",
                                       group.title, shown, shown == 1 ? "match" : "matches").out;
    *end = '\0';
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(tip.data(), end);
    ImGui::EndTooltip();
  }
  ImGui::PopID();
  return hit;
}

CardInteraction renderNormalChild(ImDrawList *draw_list, const ChildCardSpec &spec,
                                  const SearchVisualContext &ctx) {
  if (!draw_list || !spec.entry || !ImGui::GetCurrentContext()) return {};
  const ImVec2 cmin(std::floor(spec.row_min.x + std::max(0.0f, spec.indent)), std::floor(spec.row_min.y));
  const ImVec2 cmax(std::floor(spec.row_max.x), std::floor(spec.row_max.y));
  if (cmax.x - cmin.x <= 8.0f || cmax.y - cmin.y <= 8.0f) return {};

  ImGui::PushID(spec.id);
  const ChildCardFrame card = drawChildCardFrame(draw_list, cmin, cmax, spec, ctx, "##child");
  const ImVec2 imin(card.slot_min.x + 1.0f, card.slot_min.y + 1.0f);
  const ImVec2 imax(card.slot_max.x - 1.0f, card.slot_max.y - 1.0f);
  drawSpriteSlotChrome(draw_list, card.slot_min, card.slot_max, {}, &card.colors);

  const auto &entry = *spec.entry;
  if (entry.usesMissingGroundBadge()) {
    drawMissingGroundBadge(draw_list, imin, imax,
                           spec.group && spec.group->key_kind == GroupKeyKind::MissingGroundSpawns);
  } else if (entry.isCreature()) {
    drawCreatureSpriteInSlot(draw_list, imin, imax, entry.creature_name,
                             entry.creature_outfit, entry.is_npc, ctx, card.hit.hovered);
  } else {
    drawItemSpriteInSlot(draw_list, imin, imax, entry.item_id, entry.subtype, ctx, card.hit.hovered);
  }
  if (entry.is_removed) {
    const ImU32 veil = card.colors.isLightTheme ? IM_COL32(235, 235, 240, 145)
                                                : IM_COL32(18, 20, 24, 155);
    draw_list->AddRectFilled(imin, imax, veil,
                             activeSlotRounding(2.0f, card.colors.style));
  }

  drawTwoLineTextBlock(draw_list, card.slot_max.x + 8.0f, card.card_max.x - 8.0f,
                       card.card_min.y + 2.0f, card.card_max.y - 2.0f, entry, card.tokens);
  if (card.hit.hovered) renderChildSummaryTooltip(spec.display_index, entry);
  ImGui::PopID();
  return card.hit;
}

CardInteraction renderContainerChild(ImDrawList *draw_list, const ChildCardSpec &spec,
                                     const SearchVisualContext &ctx) {
  if (!draw_list || !spec.entry || !ImGui::GetCurrentContext()) return {};
  const ImVec2 cmin(std::floor(spec.row_min.x + std::max(0.0f, spec.indent)), std::floor(spec.row_min.y));
  const ImVec2 cmax(std::floor(spec.row_max.x), std::floor(spec.row_max.y));
  if (cmax.x - cmin.x <= 8.0f || cmax.y - cmin.y <= 8.0f) return {};

  ImGui::PushID(spec.id);
  const ChildCardFrame card = drawChildCardFrame(draw_list, cmin, cmax, spec, ctx, "##container");
  const ImVec2 imin(card.slot_min.x + 1.0f, card.slot_min.y + 1.0f);
  const ImVec2 imax(card.slot_max.x - 1.0f, card.slot_max.y - 1.0f);
  const bool main_hovered = card.hit.hovered && isPointInCardRect(ImGui::GetIO().MousePos, card.slot_min, card.slot_max);
  drawSpriteSlotChrome(
      draw_list, card.slot_min, card.slot_max,
      {.hovered = main_hovered,
       .accent_border = main_hovered ? card.tokens.overflow_accent : 0u,
       .accent_thickness = 1.0f},
      &card.colors);

  const auto &entry = *spec.entry;
  drawItemSpriteInSlot(draw_list, imin, imax, entry.item_id, entry.subtype, ctx, main_hovered);
  if (entry.is_removed) {
    const ImU32 veil = card.colors.isLightTheme ? IM_COL32(235, 235, 240, 145)
                                                : IM_COL32(18, 20, 24, 155);
    draw_list->AddRectFilled(imin, imax, veil,
                             activeSlotRounding(2.0f, card.colors.style));
  }

  const float content_x = card.slot_max.x + 8.0f, right_x = card.card_max.x - 8.0f;
  const float strip_y = card.card_min.y + 4.0f;
  const ContainerStripInteraction strip_hit = renderContainerContentStrip(
      draw_list, ImVec2(content_x, strip_y), std::max(0.0f, right_x - content_x),
      entry.container_items, ctx, card.hit.hovered);

  drawTwoLineTextBlock(draw_list, content_x, right_x, strip_y + kCardIconSize + 3.0f,
                       card.card_max.y - 2.0f, entry, card.tokens);

  if (!strip_hit.anyHovered()) {
    if (main_hovered) {
      std::string_view name = (spec.group && !spec.group->title.empty())
                                  ? std::string_view(spec.group->title)
                                  : std::string_view("Container");
      if (ctx.client_data && entry.item_id > 0) {
        if (const Domain::ItemType *def = ctx.client_data->getItemTypeByServerId(entry.item_id);
            def && !def->name.empty()) {
          name = def->name;
        }
      }
      std::array<char, 160> tip{};
      const auto res = std::format_to_n(tip.data(), tip.size() - 1, "{} ({})", name, entry.item_id);
      *res.out = '\0';
      ImGui::BeginTooltip();
      ImGui::TextUnformatted(tip.data(), res.out);
      ImGui::EndTooltip();
    } else if (card.hit.hovered) {
      renderChildSummaryTooltip(spec.display_index, entry);
    }
  }
  ImGui::PopID();
  return card.hit;
}

} // namespace MapEditor::UI::Widgets::Search
