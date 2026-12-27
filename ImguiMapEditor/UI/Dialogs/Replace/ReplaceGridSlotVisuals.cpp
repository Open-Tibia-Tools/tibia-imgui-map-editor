#include "UI/Dialogs/Replace/ReplaceGridSlotVisuals.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <unordered_set>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;

[[nodiscard]] Rendering::Texture *
resolveAnimatedItemTexture(Services::SpriteManager *sprites,
                           const Domain::ItemType *type, bool animate,
                           int64_t anim_ms) {
  if (!sprites || !type) {
    return nullptr;
  }
  const int frame =
      (animate && type->frames > 1)
          ? Rendering::ItemAnimation::getPhase(*type, anim_ms, 0, 0, 0)
          : 0;
  return Utils::GetItemPreview(*sprites, type, std::nullopt, frame);
}

[[nodiscard]] float calcTextW(std::string_view sv) {
  if (sv.empty() || ImGui::GetCurrentContext() == nullptr) {
    return 0.0f;
  }
  return ImGui::CalcTextSize(sv.data(), sv.data() + sv.size()).x;
}

[[nodiscard]] size_t nextUtf8Boundary(std::string_view s, size_t i) noexcept {
  size_t next = i + 1u;
  while (next < s.size() &&
         (static_cast<unsigned char>(s[next]) & 0xC0u) == 0x80u) {
    ++next;
  }
  return next;
}

[[nodiscard]] size_t fitUtf8Prefix(std::string_view s, float max_w) {
  size_t best = 0u;
  for (size_t i = 0u; i < s.size();) {
    const size_t next = nextUtf8Boundary(s, i);
    if (calcTextW(s.substr(0u, next)) > max_w) {
      break;
    }
    best = next;
    i = next;
  }
  return best;
}

void drawMiniSpriteIcon(const ReplaceDialogRenderContext &ctx, uint16_t item_id,
                        const Brushes::IBrush *brush, float size,
                        const PaletteSlotColors &colors, int64_t anim_ms) {
  const ImVec2 p_min = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(size, size));
  ImDrawList *dl = ImGui::GetWindowDrawList();
  if (!brush) {
    drawCompactItemPreview(dl, p_min, size, item_id, ctx, colors, anim_ms);
    return;
  }
  const ImVec2 s_min(std::floor(p_min.x), std::floor(p_min.y));
  const ImVec2 s_max(s_min.x + std::floor(size), s_min.y + std::floor(size));
  const float inset = std::min(kPaletteSlotIconInset, size * 0.12f);
  const float icon_sz = std::max(1.0f, (s_max.x - s_min.x) - 2.0f * inset);
  const ReplaceGridSlotVisuals vis =
      resolveReplaceGridSlotVisuals(ctx, item_id, brush, false, anim_ms);
  renderGridSlot(dl,
                 {.cellMin = s_min,
                  .cellMax = s_max,
                  .iconSize = icon_sz,
                  .preview = &vis.preview,
                  .label = {},
                  .dogEarCategory = vis.dog_ear,
                  .indicator = vis.indicator,
                  .showLabels = false,
                  .showDogEar = false,
                  .showDecayBadge = false,
                  .selected = false,
                  .hovered = false},
                 colors);
}

} // namespace

std::string_view ellipsizeUtf8Line(std::string_view s, float max_w, char *buf,
                                   size_t cap) {
  if (s.empty()) {
    return s;
  }
  if (max_w > 0.0f && calcTextW(s) <= max_w) {
    return s;
  }
  constexpr std::string_view kDots = "...";
  if (!buf || cap <= kDots.size() + 1u) {
    return (max_w > 0.0f && calcTextW(kDots) <= max_w) ? kDots
                                                       : std::string_view{};
  }
  const float dots_w = calcTextW(kDots);
  if (max_w <= dots_w) {
    std::memcpy(buf, kDots.data(), kDots.size());
    buf[kDots.size()] = '\0';
    return {buf, kDots.size()};
  }
  size_t keep =
      std::min(fitUtf8Prefix(s, max_w - dots_w), cap - kDots.size() - 1u);
  while (keep > 0u && keep < s.size() &&
         (static_cast<unsigned char>(s[keep]) & 0xC0u) == 0x80u) {
    --keep;
  }
  if (keep > 0u) {
    std::memcpy(buf, s.data(), keep);
  }
  std::memcpy(buf + keep, kDots.data(), kDots.size());
  buf[keep + kDots.size()] = '\0';
  return {buf, keep + kDots.size()};
}

void collectBrushOwnedItemIds(const Brushes::IBrush *brush,
                              std::span<const uint16_t> scope_filter_sorted,
                              std::vector<uint16_t> &out) {
  out.clear();
  if (!brush) {
    return;
  }

  std::vector<uint16_t> raw_ids;
  brush->collectOwnedItemIds(raw_ids);
  const uint16_t preview_id = brush->getPreviewItemId();
  if (preview_id != 0u) {
    raw_ids.push_back(preview_id);
  }

  std::unordered_set<uint16_t> seen;
  seen.reserve(raw_ids.size());
  out.reserve(raw_ids.size());
  for (const uint16_t id : raw_ids) {
    if (id == 0u || !seen.insert(id).second) {
      continue;
    }
    if (!scope_filter_sorted.empty() &&
        !std::binary_search(scope_filter_sorted.begin(),
                            scope_filter_sorted.end(), id)) {
      continue;
    }
    out.push_back(id);
  }
}

ReplaceGridSlotVisuals
resolveReplaceGridSlotVisuals(const ReplaceDialogRenderContext &ctx,
                              uint16_t item_id, const Brushes::IBrush *brush,
                              bool hovered, int64_t anim_ms) {
  ReplaceGridSlotVisuals out;
  out.preview.fallbackLabel = "?";
  const bool animate =
      ctx.ui_animation_mode == UiAnimationMode::Always ||
      (ctx.ui_animation_mode == UiAnimationMode::OnHover && hovered);

  if (brush) {
    out.dog_ear = classifyBrushDogEarCategory(brush->getType());
    if (ctx.client_data) {
      out.indicator = Utils::resolveBrushIndicator(brush, ctx.client_data,
                                                   ctx.technical_items);
      if (out.indicator == Core::TileIndicatorType::None) {
        out.preview = Utils::ResolveBrushPreview(
            brush, ctx.client_data, ctx.sprite_manager, animate, anim_ms);
      }
      return out;
    }
    const uint16_t pid = brush->getPreviewItemId();
    out.preview.fallbackLabel =
        brush->getName().empty() ? std::string("?") : brush->getName();
    if (const Domain::ItemType *t =
            (pid != 0u && ctx.item_store)
                ? ctx.item_store->getItemTypeByServerId(pid)
                : nullptr) {
      out.preview.texture =
          resolveAnimatedItemTexture(ctx.sprite_manager, t, animate, anim_ms);
      out.preview.isItem = true;
      out.preview.previewId = pid;
    }
    return out;
  }

  out.preview.isItem = true;
  out.preview.previewId = item_id;
  const Domain::ItemType *type =
      ctx.item_store ? ctx.item_store->getItemTypeByServerId(item_id) : nullptr;
  if (!type && ctx.client_data) {
    type = ctx.client_data->getItemTypeByServerId(item_id);
  }
  out.show_decay = ctx.show_decay_markers && type && type->decays();
  if (const auto *b = (ctx.brush_registry && item_id != 0u)
                          ? ctx.brush_registry->getBrushForItem(item_id)
                          : nullptr) {
    out.dog_ear = classifyBrushDogEarCategory(b->getType());
  }
  if (ctx.client_data) {
    out.indicator =
        Utils::resolveItemIndicator(type, ctx.client_data, ctx.technical_items);
  }
  if (out.indicator == Core::TileIndicatorType::None) {
    out.preview.texture =
        resolveAnimatedItemTexture(ctx.sprite_manager, type, animate, anim_ms);
  }
  return out;
}

void drawCompactItemPreview(ImDrawList *dl, ImVec2 p_min, float sz,
                            uint16_t item_id,
                            const ReplaceDialogRenderContext &ctx,
                            const PaletteSlotColors &slot_colors,
                            int64_t anim_ms) {
  if (!dl || sz <= 2.0f) {
    return;
  }
  const ImVec2 s_min(std::floor(p_min.x), std::floor(p_min.y));
  const ImVec2 s_max(s_min.x + std::floor(sz), s_min.y + std::floor(sz));
  const float inset = std::min(kPaletteSlotIconInset, sz * 0.12f);
  const float icon_sz = std::max(1.0f, (s_max.x - s_min.x) - 2.0f * inset);
  const ReplaceGridSlotVisuals vis =
      resolveReplaceGridSlotVisuals(ctx, item_id, nullptr, false, anim_ms);
  renderGridSlot(dl,
                 {.cellMin = s_min,
                  .cellMax = s_max,
                  .iconSize = icon_sz,
                  .preview = &vis.preview,
                  .label = {},
                  .dogEarCategory = vis.dog_ear,
                  .indicator = vis.indicator,
                  .showLabels = false,
                  .showDogEar = false,
                  .showDecayBadge = false,
                  .selected = false,
                  .hovered = false},
                 slot_colors);
}

void drawReplaceGridCaptionLabel(ImDrawList *dl, float x0, float x1, float y0,
                                 float y1, std::string_view label,
                                 const PaletteSlotColors &colors) {
  if (!dl || label.empty() || y1 <= y0 + 4.0f) {
    return;
  }
  Typography::ScopedFont small_font(Typography::Role::Small);
  const float max_w = std::max(8.0f, (x1 - x0) - 4.0f);
  const float line_h = ImGui::GetTextLineHeight();
  const float cx = (x0 + x1) * 0.5f;

  std::string_view l1 = label;
  std::string_view l2{};
  if (calcTextW(label) > max_w) {
    if (const size_t d = label.find(" - ");
        d != std::string_view::npos && d > 0u &&
        calcTextW(label.substr(0u, d)) <= max_w) {
      l1 = label.substr(0u, d);
      l2 = label.substr(d + 3u);
    } else {
      size_t split = std::string_view::npos;
      for (size_t i = 1u; i < label.size(); ++i) {
        if (label[i] != ' ' && label[i] != '-') {
          continue;
        }
        if (calcTextW(label.substr(0u, label[i] == '-' ? i + 1u : i)) <=
            max_w) {
          split = i;
        } else {
          break;
        }
      }
      if (split != std::string_view::npos) {
        l1 = label.substr(0u, label[split] == '-' ? split + 1u : split);
        l2 = label.substr(split + 1u);
      } else {
        const size_t cut =
            std::max(fitUtf8Prefix(label, max_w), nextUtf8Boundary(label, 0u));
        l1 = label.substr(0u, cut);
        l2 = label.substr(cut);
      }
    }
    auto isSep = [](char c) { return c == ' ' || c == '-' || c == '\t'; };
    while (!l1.empty() && isSep(l1.back())) l1.remove_suffix(1u);
    while (!l2.empty() && isSep(l2.front())) l2.remove_prefix(1u);
    while (!l2.empty() && isSep(l2.back())) l2.remove_suffix(1u);
  }

  std::array<char, 128> b1{};
  std::array<char, 128> b2{};
  l1 = ellipsizeUtf8Line(l1, max_w, b1.data(), b1.size());
  if (!l2.empty()) {
    l2 = ellipsizeUtf8Line(l2, max_w, b2.data(), b2.size());
  }

  dl->PushClipRect(ImVec2(x0 + 2.0f, y0 + 1.0f), ImVec2(x1 - 2.0f, y1 - 1.0f),
                   true);
  auto drawLine = [&](std::string_view sv, float y) {
    if (!sv.empty()) {
      dl->AddText(ImVec2(std::floor(cx - calcTextW(sv) * 0.5f), std::floor(y)),
                  colors.textPrimary, sv.data(), sv.data() + sv.size());
    }
  };
  if (l2.empty()) {
    drawLine(l1, y0 + ((y1 - y0) - line_h) * 0.5f);
  } else {
    const float sy =
        y0 + std::max(1.0f, ((y1 - y0) - (line_h * 2.0f + 1.0f)) * 0.5f);
    drawLine(l1, sy);
    drawLine(l2, sy + line_h + 1.0f);
  }
  dl->PopClipRect();
}

void drawMultiSelectSlotOverlay(ImDrawList *dl, ImVec2 slot_min,
                                ImVec2 slot_max) {
  if (!dl) {
    return;
  }
  const float x0 = std::floor(slot_min.x);
  const float y0 = std::floor(slot_min.y);
  const float x1 = std::floor(slot_max.x);
  const float y1 = std::floor(slot_max.y);
  if (x1 <= x0 + 4.0f || y1 <= y0 + 4.0f) {
    return;
  }

  // Crisp 2px theme-adaptive selection border
  const ImU32 border_col = ImGui::ColorConvertFloat4ToU32(SC::InfoText());
  dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + 2.0f), border_col, 0.0f);
  dl->AddRectFilled(ImVec2(x0, y1 - 2.0f), ImVec2(x1, y1), border_col, 0.0f);
  dl->AddRectFilled(ImVec2(x0, y0 + 2.0f), ImVec2(x0 + 2.0f, y1 - 2.0f),
                    border_col, 0.0f);
  dl->AddRectFilled(ImVec2(x1 - 2.0f, y0 + 2.0f), ImVec2(x1, y1 - 2.0f),
                    border_col, 0.0f);

  // Compact top-right 12x12 SC::INFO check badge
  constexpr float kBadgeSz = 12.0f;
  const ImVec2 b_max(x1 - 1.0f, y0 + 1.0f + kBadgeSz);
  const ImVec2 b_min(b_max.x - kBadgeSz, y0 + 1.0f);
  const ImVec4 bg = SC::INFO;
  const ImU32 fg = ImGui::ColorConvertFloat4ToU32(SC::AccentButtonText(bg));
  dl->AddRectFilled(b_min, b_max, ImGui::ColorConvertFloat4ToU32(bg), 2.0f);

  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const ImVec2 tsz = ImGui::CalcTextSize(ICON_FA_CHECK);
    dl->PushClipRect(b_min, b_max, true);
    dl->AddText(ImVec2(std::floor(b_min.x + (kBadgeSz - tsz.x) * 0.5f),
                       std::floor(b_min.y + (kBadgeSz - tsz.y) * 0.5f)),
                fg, ICON_FA_CHECK);
    dl->PopClipRect();
  }
}

void renderSingleItemDragPreview(uint16_t item_id,
                                 std::string_view prefix_label,
                                 const ReplaceDialogRenderContext &ctx,
                                 const PaletteSlotColors &slot_colors,
                                 int64_t anim_ms) {
  constexpr float kIconSz = 20.0f;
  drawMiniSpriteIcon(ctx, item_id, nullptr, kIconSz, slot_colors, anim_ms);
  ImGui::SameLine(0.0f, 6.0f);

  const Domain::ItemType *type =
      ctx.item_store ? ctx.item_store->getItemTypeByServerId(item_id) : nullptr;
  if (!type && ctx.client_data) {
    type = ctx.client_data->getItemTypeByServerId(item_id);
  }
  const std::string display = formatRawDisplayName(item_id, type);

  Typography::ScopedFont small_font(Typography::Role::Small);
  const float line_h = ImGui::GetTextLineHeight();
  if (kIconSz > line_h) {
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (kIconSz - line_h) * 0.5f);
  }
  if (prefix_label.empty()) {
    ImGui::TextUnformatted(display.data(), display.data() + display.size());
  } else {
    std::array<char, 160> buf{};
    const auto res = std::format_to_n(buf.data(), buf.size() - 1u, "{}: {}",
                                      prefix_label, display);
    *res.out = '\0';
    ImGui::TextUnformatted(buf.data(), res.out);
  }
}

void renderMultiItemDragPreview(const ReplaceDialogRenderContext &ctx,
                                std::span<const uint16_t> item_ids,
                                std::string_view single_label) {
  constexpr float kIconSz = 20.0f;
  constexpr size_t kMaxIcons = 4u;
  const PaletteSlotColors slot_colors = resolvePaletteSlotColors();
  const size_t shown = std::min(item_ids.size(), kMaxIcons);
  for (size_t k = 0u; k < shown; ++k) {
    if (k > 0u) {
      ImGui::SameLine(0.0f, 3.0f);
    }
    drawMiniSpriteIcon(ctx, item_ids[k], nullptr, kIconSz, slot_colors, 0);
  }
  if (item_ids.size() > kMaxIcons) {
    ImGui::SameLine(0.0f, 4.0f);
    Typography::ScopedFont small_bold(Typography::Role::Small,
                                      Typography::Weight::Bold);
    std::array<char, 24> extra{};
    *std::format_to_n(extra.data(), extra.size() - 1u, "+{}",
                      item_ids.size() - kMaxIcons)
         .out = '\0';
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(SC::InfoText(), "%s", extra.data());
  }
  if (shown > 0u) {
    ImGui::SameLine(0.0f, 6.0f);
  }
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const float line_h = ImGui::GetTextLineHeight();
    if (kIconSz > line_h) {
      ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (kIconSz - line_h) * 0.5f);
    }
    if (item_ids.size() == 1u && !single_label.empty()) {
      ImGui::TextUnformatted(single_label.data(),
                             single_label.data() + single_label.size());
    } else {
      std::array<char, 64> drag_lbl{};
      *std::format_to_n(drag_lbl.data(), drag_lbl.size() - 1u,
                        "Dragging {} {}", item_ids.size(),
                        item_ids.size() == 1u ? "item" : "items")
           .out = '\0';
      ImGui::TextUnformatted(drag_lbl.data());
    }
  }
}

void renderBrushDragPreview(const ReplaceDialogRenderContext &ctx,
                            const Brushes::IBrush *brush, size_t item_count,
                            bool scoped) {
  constexpr float kIconSz = 20.0f;
  const PaletteSlotColors slot_colors = resolvePaletteSlotColors();
  if (brush) {
    drawMiniSpriteIcon(ctx, brush->getPreviewItemId(), brush, kIconSz,
                       slot_colors, 0);
    ImGui::SameLine(0.0f, 6.0f);
  }
  Typography::ScopedFont small_font(Typography::Role::Small);
  const float line_h = ImGui::GetTextLineHeight();
  if (kIconSz > line_h) {
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (kIconSz - line_h) * 0.5f);
  }
  std::array<char, 128> lbl{};
  const std::string_view name =
      (brush && !brush->getName().empty()) ? std::string_view(brush->getName())
                                           : std::string_view("Brush");
  if (item_count == 0u) {
    *std::format_to_n(lbl.data(), lbl.size() - 1u, "{} (no items in scope)",
                      name)
         .out = '\0';
  } else if (scoped) {
    *std::format_to_n(lbl.data(), lbl.size() - 1u, "{} ({} {} in scope)", name,
                      item_count, item_count == 1u ? "item" : "items")
         .out = '\0';
  } else {
    *std::format_to_n(lbl.data(), lbl.size() - 1u, "{} ({} {})", name,
                      item_count, item_count == 1u ? "item" : "items")
         .out = '\0';
  }
  ImGui::TextUnformatted(lbl.data());
}

} // namespace MapEditor::UI::Dialogs
