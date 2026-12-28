#include "UI/Widgets/Search/SearchSlotBadges.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <string_view>

#include "Core/TileIndicatorTypes.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Core/Texture.h"
#include "Services/ClientDataService.h"
#include "Services/TechnicalItemRegistry.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/TileIndicatorPainter.h"

namespace MapEditor::UI::Widgets::Search {
namespace {

constexpr size_t kMaxOverflowPreviewItems = 6;

[[nodiscard]] bool shouldAnimate(UiAnimationMode mode, bool hovered) noexcept {
  return mode == UiAnimationMode::Always || (mode == UiAnimationMode::OnHover && hovered);
}

[[nodiscard]] int64_t effectiveElapsedMs(const SearchVisualContext &ctx) {
  if (ctx.elapsed_ms > 0) return ctx.elapsed_ms;
  return ImGui::GetCurrentContext() ? static_cast<int64_t>(ImGui::GetTime() * 1000.0) : 0;
}

[[nodiscard]] bool pointInRect(ImVec2 pt, ImVec2 rmin, ImVec2 rmax) noexcept {
  return pt.x >= rmin.x && pt.x < rmax.x && pt.y >= rmin.y && pt.y < rmax.y;
}

void drawCenteredText(ImDrawList *dl, ImVec2 min_p, ImVec2 max_p, ImU32 col, std::string_view text) {
  if (!dl || text.empty() || !ImGui::GetCurrentContext()) return;
  const ImVec2 sz = ImGui::CalcTextSize(text.data(), text.data() + text.size());
  const ImVec2 pos(std::floor(min_p.x + ((max_p.x - min_p.x) - sz.x) * 0.5f),
                   std::floor(min_p.y + ((max_p.y - min_p.y) - sz.y) * 0.5f));
  dl->PushClipRect(min_p, max_p, true);
  dl->AddText(pos, col, text.data(), text.data() + text.size());
  dl->PopClipRect();
}

void drawMissingFallback(ImDrawList *dl, ImVec2 smin, ImVec2 smax, const PaletteSlotColors &c) {
  dl->AddRectFilled(smin, smax, c.missingSpriteWell,
                    activeSlotRounding(2.0f, c.style));
  Typography::ScopedFont small_font(Typography::Role::Small);
  const SearchTokenColors tokens = resolveSearchTokenColors(c.isLightTheme);
  drawCenteredText(dl, smin, smax, tokens.meta_muted, "?");
}

void drawFittedTexture(ImDrawList *dl, const Rendering::Texture &tex, ImVec2 smin, ImVec2 smax) {
  const Utils::FittedRect fit = Utils::FitSpriteInSlot(
      smin, smax, static_cast<float>(std::max<uint32_t>(1u, tex.getWidth())),
      static_cast<float>(std::max<uint32_t>(1u, tex.getHeight())));
  UI::addImageNearest(dl, Core::TextureHandle::fromUint(tex.id()),
                      ImVec2(fit.min_x, fit.min_y),
                      ImVec2(fit.max_x, fit.max_y), ImVec2(0.0f, 0.0f),
                      ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
}

[[nodiscard]] std::string_view lookupItemName(const Services::ClientDataService *data,
                                              uint32_t item_id) noexcept {
  if (data && item_id > 0) {
    if (const Domain::ItemType *def = data->getItemTypeByServerId(item_id); def && !def->name.empty()) {
      return def->name;
    }
  }
  return "Item";
}

char *formatContainedLabel(char *dst, size_t cap, std::string_view prefix,
                           const Domain::Search::ContainedItemSummary &item,
                           const Services::ClientDataService *data) {
  const std::string_view name = lookupItemName(data, item.item_id);
  char *end = (item.count > 1)
                  ? std::format_to_n(dst, cap, "{}{}x {} ({})", prefix, item.count, name, item.item_id).out
                  : std::format_to_n(dst, cap, "{}{} ({})", prefix, name, item.item_id).out;
  *end = '\0';
  return end;
}

void renderOverflowTooltip(std::span<const Domain::Search::ContainedItemSummary> items,
                           size_t visible_slots, size_t overflow_count,
                           const Services::ClientDataService *data) {
  std::array<char, 160> buf{};
  ImGui::BeginTooltip();
  const auto hdr = std::format_to_n(buf.data(), buf.size() - 1, "+{} more {} in container",
                                    overflow_count, overflow_count == 1 ? "item" : "items");
  *hdr.out = '\0';
  ImGui::TextUnformatted(buf.data(), hdr.out);
  const size_t preview_end = std::min(items.size(), visible_slots + kMaxOverflowPreviewItems);
  for (size_t i = visible_slots; i < preview_end; ++i) {
    char *end = formatContainedLabel(buf.data(), buf.size() - 1, "- ", items[i], data);
    ImGui::TextUnformatted(buf.data(), end);
  }
  if (items.size() > preview_end) {
    const auto tail = std::format_to_n(buf.data(), buf.size() - 1, "... and {} more",
                                       items.size() - preview_end);
    *tail.out = '\0';
    ImGui::TextUnformatted(buf.data(), tail.out);
  }
  ImGui::EndTooltip();
}

} // namespace

void drawStackCountBadge(ImDrawList *draw_list, ImVec2 slot_min, ImVec2 slot_max, uint16_t count) {
  if (!draw_list || count <= 1 || !ImGui::GetCurrentContext()) return;
  std::array<char, 16> buf{};
  const auto [end, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), count);
  if (ec != std::errc{}) return;

  Typography::ScopedFont small_font(Typography::Role::Small);
  const ImVec2 sz = ImGui::CalcTextSize(buf.data(), end);
  constexpr float kPadX = 2.0f;
  constexpr float kPadY = 0.5f;
  constexpr float kRounding = 2.0f;
  constexpr float kInset = 1.0f;

  const float pill_w = std::ceil(sz.x + kPadX * 2.0f);
  const float pill_h = std::ceil(sz.y + kPadY * 2.0f);
  const float pill_x1 = std::floor(slot_max.x - kInset);
  const float pill_y1 = std::floor(slot_max.y - kInset);
  const float pill_x0 = std::floor(std::max(slot_min.x + kInset, pill_x1 - pill_w));
  const float pill_y0 = std::floor(std::max(slot_min.y + kInset, pill_y1 - pill_h));
  const float text_x = std::floor(pill_x0 + ((pill_x1 - pill_x0) - sz.x) * 0.5f);
  const float text_y = std::floor(pill_y0 + ((pill_y1 - pill_y0) - sz.y) * 0.5f);

  draw_list->PushClipRect(slot_min, slot_max, true);
  draw_list->AddRectFilled(ImVec2(pill_x0, pill_y0), ImVec2(pill_x1, pill_y1),
                           IM_COL32(14, 16, 20, 215), kRounding);
  draw_list->AddRect(ImVec2(pill_x0, pill_y0), ImVec2(pill_x1, pill_y1),
                     IM_COL32(255, 255, 255, 36), kRounding, 1.0f);
  draw_list->AddText(ImVec2(text_x, text_y), IM_COL32(255, 255, 255, 255), buf.data(), end);
  draw_list->PopClipRect();
}

void drawMissingGroundBadge(ImDrawList *draw_list, ImVec2 min, ImVec2 max, bool is_spawn_group) {
  if (!draw_list) return;
  if (is_spawn_group) {
    drawTileIndicator(draw_list, Core::TileIndicatorType::Spawn, min, max);
    return;
  }
  // Dark neutral slot backing ensures the 50% #FFCC00 wash stays vivid on both
  // Light and Dark themes while matching the canvas Missing Ground overlay 1:1.
  const ImVec2 bmin(std::round(min.x), std::round(min.y));
  const ImVec2 bmax(std::round(max.x), std::round(max.y));
  if (bmax.x <= bmin.x + 2.0f || bmax.y <= bmin.y + 2.0f) return;
  draw_list->AddRectFilled(bmin, bmax, IM_COL32(13, 13, 18, 255), 0.0f);
  drawTwoLineMapTileIndicator(draw_list, kMissingGroundIndicatorSpec, min, max, 1.0f);
}

void drawItemSpriteInSlot(ImDrawList *draw_list, ImVec2 slot_min, ImVec2 slot_max,
                          uint32_t item_id, uint16_t subtype,
                          const SearchVisualContext &ctx, bool hovered) {
  if (!draw_list || slot_max.x <= slot_min.x || slot_max.y <= slot_min.y) return;
  const PaletteSlotColors colors = resolveSearchSlotColors(ctx);
  const Domain::ItemType *type =
      (ctx.client_data && item_id > 0) ? ctx.client_data->getItemTypeByServerId(item_id) : nullptr;

  if (ctx.technical_items && item_id > 0) {
    const Core::TileIndicatorType ind =
        type ? Utils::resolveItemIndicator(type, ctx.client_data, ctx.technical_items)
             : ctx.technical_items->classify(
                   item_id, 0,
                   ctx.client_data && ctx.client_data->getDataSource() != Domain::ItemDataSource::Protobuf);
    if (ind != Core::TileIndicatorType::None) {
      drawTileIndicator(draw_list, ind, slot_min, slot_max);
      return;
    }
  }

  if (type && ctx.sprite_manager) {
    const int frame = (shouldAnimate(ctx.animation_mode, hovered) && type->frames > 1)
                          ? Rendering::ItemAnimation::getPhase(*type, effectiveElapsedMs(ctx), 0, 0, 0)
                          : 0;
    const auto opt_sub = subtype > 0 ? std::optional<uint16_t>{subtype} : std::nullopt;
    if (const Rendering::Texture *tex = Utils::GetItemPreview(*ctx.sprite_manager, type, opt_sub, frame);
        tex && tex->isValid()) {
      drawFittedTexture(draw_list, *tex, slot_min, slot_max);
      return;
    }
  }
  drawMissingFallback(draw_list, slot_min, slot_max, colors);
}

void drawCreatureSpriteInSlot(ImDrawList *draw_list, ImVec2 slot_min, ImVec2 slot_max,
                              std::string_view creature_name, const Domain::Outfit &outfit,
                              bool is_npc, const SearchVisualContext &ctx, bool hovered) {
  if (!draw_list || slot_max.x <= slot_min.x || slot_max.y <= slot_min.y) return;
  const PaletteSlotColors colors = resolveSearchSlotColors(ctx);
  if (ctx.client_data && ctx.sprite_manager) {
    Utils::CreaturePreviewOptions opts{
        .kind = is_npc ? Utils::CreaturePreviewKind::Npc : Utils::CreaturePreviewKind::Monster,
        .animate = shouldAnimate(ctx.animation_mode, hovered),
        .elapsed_ms = effectiveElapsedMs(ctx),
    };
    Utils::CreaturePreviewResult preview;
    if (outfit.lookType > 0 || outfit.lookItem > 0) {
      preview = Utils::GetCreaturePreview(*ctx.client_data, *ctx.sprite_manager, outfit, opts);
    }
    if (!preview && !creature_name.empty()) {
      preview = Utils::GetCreaturePreview(*ctx.client_data, *ctx.sprite_manager, creature_name, opts);
      if (!preview) {
        opts.kind = Utils::CreaturePreviewKind::Any;
        preview = Utils::GetCreaturePreview(*ctx.client_data, *ctx.sprite_manager, creature_name, opts);
      }
    }
    if (preview.texture && preview.texture->isValid()) {
      drawFittedTexture(draw_list, *preview.texture, slot_min, slot_max);
      return;
    }
  }
  drawMissingFallback(draw_list, slot_min, slot_max, colors);
}

ContainerStripInteraction renderContainerContentStrip(
    ImDrawList *draw_list, ImVec2 origin, float available_width,
    std::span<const Domain::Search::ContainedItemSummary> items,
    const SearchVisualContext &ctx, bool allow_hover) {
  ContainerStripInteraction result{};
  if (!draw_list || available_width <= 0.0f) return result;

  const PaletteSlotColors colors = resolveSearchSlotColors(ctx);
  const SearchTokenColors tokens = resolveSearchTokenColors(colors.isLightTheme);
  const float base_x = std::floor(origin.x), base_y = std::floor(origin.y);
  const bool has_ctx = ImGui::GetCurrentContext() != nullptr;
  const ImVec2 mouse = has_ctx ? ImGui::GetIO().MousePos : ImVec2(-1.0e9f, -1.0e9f);
  const ImU32 hover_col = tokens.overflow_accent;
  const ContainerStripLayout layout = computeContainerStripLayout(available_width, items.size());

  if (layout.show_empty_placeholder) {
    if (available_width >= kContainerSlotSize) {
      const ImVec2 smin(base_x, base_y), smax(base_x + kContainerSlotSize, base_y + kContainerSlotSize);
      const bool hovered = allow_hover && has_ctx && pointInRect(mouse, smin, smax);
      drawSpriteSlotChrome(draw_list, smin, smax, {.hovered = hovered}, &colors);
      if (hovered) {
        result.empty_slot_hovered = true;
        ImGui::BeginTooltip();
        ImGui::TextUnformatted("Empty container");
        ImGui::EndTooltip();
      }
    }
    const float lx = base_x + kContainerSlotSize + 8.0f;
    if (has_ctx && lx + 12.0f < base_x + available_width) {
      Typography::ScopedFont small_font(Typography::Role::Small);
      const float ty = std::floor(base_y + (kContainerSlotSize - ImGui::GetTextLineHeight()) * 0.5f);
      draw_list->PushClipRect(ImVec2(lx, base_y), ImVec2(base_x + available_width, base_y + kContainerSlotSize), true);
      draw_list->AddText(ImVec2(lx, ty), tokens.meta_muted, "(empty)");
      draw_list->PopClipRect();
    }
    return result;
  }

  for (size_t i = 0; i < layout.visible_item_slots; ++i) {
    const float sx = std::floor(base_x + static_cast<float>(i) * kContainerSlotStep);
    const ImVec2 smin(sx, base_y), smax(sx + kContainerSlotSize, base_y + kContainerSlotSize);
    const ImVec2 imin(smin.x + 1.0f, smin.y + 1.0f), imax(smax.x - 1.0f, smax.y - 1.0f);
    const bool hovered = allow_hover && has_ctx && pointInRect(mouse, smin, smax);
    drawSpriteSlotChrome(
        draw_list, smin, smax,
        {.hovered = hovered,
         .accent_border = hovered ? hover_col : 0u,
         .accent_thickness = 1.0f},
        &colors);
    drawItemSpriteInSlot(draw_list, imin, imax, items[i].item_id, items[i].subtype, ctx, hovered);
    if (items[i].count > 1) drawStackCountBadge(draw_list, imin, imax, items[i].count);
    if (hovered) {
      result.hovered_item_index = i;
      std::array<char, 160> tip{};
      char *end = formatContainedLabel(tip.data(), tip.size() - 1, "", items[i], ctx.client_data);
      ImGui::BeginTooltip();
      ImGui::TextUnformatted(tip.data(), end);
      ImGui::EndTooltip();
    }
  }

  if (layout.overflow_count > 0) {
    const float ox = std::floor(base_x + static_cast<float>(layout.visible_item_slots) * kContainerSlotStep);
    if (ox + kContainerSlotSize <= base_x + available_width + 0.5f) {
      const ImVec2 omin(ox, base_y), omax(ox + kContainerSlotSize, base_y + kContainerSlotSize);
      const bool hovered = allow_hover && has_ctx && pointInRect(mouse, omin, omax);
      drawSpriteSlotChrome(
          draw_list, omin, omax,
          {.hovered = hovered,
           .accent_border = hovered ? hover_col : 0u,
           .accent_thickness = 1.0f},
          &colors);
      std::array<char, 24> buf{};
      const auto res = std::format_to_n(buf.data(), buf.size() - 1, "+{}", layout.overflow_count);
      *res.out = '\0';
      {
        Typography::ScopedFont small_font(Typography::Role::Small);
        drawCenteredText(draw_list, omin, omax, hover_col,
                         std::string_view(buf.data(), static_cast<size_t>(res.out - buf.data())));
      }
      if (hovered) {
        result.overflow_hovered = true;
        renderOverflowTooltip(items, layout.visible_item_slots, layout.overflow_count, ctx.client_data);
      }
    }
  }
  return result;
}

} // namespace MapEditor::UI::Widgets::Search
