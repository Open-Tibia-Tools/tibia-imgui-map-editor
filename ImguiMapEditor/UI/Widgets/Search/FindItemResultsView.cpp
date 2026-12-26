#include "UI/Widgets/Search/FindItemResultsView.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <imgui.h>
#include <optional>
#include <string_view>

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI::Widgets::Search {

namespace {

namespace SC = SemanticColors;
constexpr float kListColImageW = 56.0f;
constexpr float kListColSidW = 100.0f;
constexpr float kListColCidW = 100.0f;
constexpr float kListIconSize = 32.0f;

struct SlotVisuals {
  UI::Utils::ResolvedBrushPreview preview;
  Core::TileIndicatorType indicator = Core::TileIndicatorType::None;
  PaletteDogEarCategory dog_ear = PaletteDogEarCategory::DefaultRaw;
  bool show_decay = false;
};

[[nodiscard]] SlotVisuals resolveSlotVisuals(const FindItemResultsViewContext &ctx,
                                             const Services::Search::CatalogEntry &entry,
                                             bool hovered, int64_t anim_ms) {
  SlotVisuals out;
  out.preview.fallbackLabel = "?";
  out.show_decay = ctx.options.show_decay_markers && !entry.is_creature && entry.has_decay;
  const bool animate = ctx.options.animation_mode == UiAnimationMode::Always ||
                       (ctx.options.animation_mode == UiAnimationMode::OnHover && hovered);
  if (entry.is_creature) {
    out.preview.isCreature = true;
    out.preview.previewId = static_cast<uint32_t>(entry.creature_outfit.lookType);
    if (ctx.client_data && ctx.sprite_manager) {
      const auto kind = entry.is_npc ? UI::Utils::CreaturePreviewKind::Npc : UI::Utils::CreaturePreviewKind::Monster;
      out.preview.texture = UI::Utils::GetCreaturePreview(
          *ctx.client_data, *ctx.sprite_manager, entry.creature_outfit,
          {.kind = kind, .animate = animate, .elapsed_ms = anim_ms}).texture;
    }
    return out;
  }

  out.preview.isItem = true;
  out.preview.previewId = entry.server_id;
  if (ctx.options.show_brush_indicator && ctx.brush_registry && entry.server_id > 0 &&
      entry.server_id <= 0xFFFFu) {
    if (const auto *b = ctx.brush_registry->getBrushForItem(static_cast<uint16_t>(entry.server_id))) {
      out.dog_ear = classifyBrushDogEarCategory(b->getType());
    }
  }
  const auto *type =
      ctx.client_data ? ctx.client_data->getItemTypeByServerId(entry.server_id) : nullptr;
  out.indicator = UI::Utils::resolveItemIndicator(type, ctx.client_data, ctx.technical_items);
  if (out.indicator == Core::TileIndicatorType::None && ctx.sprite_manager && type) {
    const int frame = (animate && type->frames > 1)
                          ? Rendering::ItemAnimation::getPhase(*type, anim_ms, 0, 0, 0) : 0;
    out.preview.texture = UI::Utils::GetItemPreview(*ctx.sprite_manager, type, std::nullopt, frame);
  }
  return out;
}

void drawListSlotIcon(ImDrawList *dl, ImVec2 s_min, ImVec2 s_max, const SlotVisuals &vis,
                      bool show_dog_ear, bool selected, bool hovered,
                      const PaletteSlotColors &colors) {
  drawSpriteSlotChrome(dl, s_min, s_max, {.selected = selected, .hovered = hovered},
                       &colors);
  const ImVec2 i_min(s_min.x + kPaletteSlotIconInset, s_min.y + kPaletteSlotIconInset);
  const ImVec2 i_max(s_max.x - kPaletteSlotIconInset, s_max.y - kPaletteSlotIconInset);
  if (vis.indicator != Core::TileIndicatorType::None) drawTileIndicator(dl, vis.indicator, i_min, i_max);
  else drawSlotSprite(dl, i_min, i_max, vis.preview, colors);
  if (show_dog_ear) drawDogEarBadge(dl, i_min, i_max, vis.dog_ear, colors.isLightTheme);
  if (vis.show_decay) drawDecayBadge(dl, i_min, i_max, colors);
}

void drawIdCellText(bool is_creature, uint32_t value, float pad_y) {
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + pad_y);
  if (is_creature) {
    ImGui::TextUnformatted("-");
    return;
  }
  std::array<char, 24> buf{};
  const auto res = std::format_to_n(buf.data(), buf.size() - 1, "{}", value);
  *res.out = '\0';
  ImGui::TextUnformatted(buf.data(), res.out);
}

void scrollRangeIntoView(float item_top, float item_bot, float visible_h) {
  const float scroll_y = ImGui::GetScrollY();
  if (item_top < scroll_y) ImGui::SetScrollY(item_top);
  else if (item_bot > scroll_y + visible_h) ImGui::SetScrollY(std::max(0.0f, item_bot - visible_h));
}

bool consumeChildWheelScroll(PaletteTooltipCard &tooltip_card) {
  const ImGuiIO &io = ImGui::GetIO();
  if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
      (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f)) {
    tooltip_card.onWheel();
    return true;
  }
  return false;
}

void drawCreatureFallbackTooltip(const Services::Search::CatalogEntry &entry) {
  ImGui::BeginTooltip();
  ImGui::TextUnformatted(entry.name.data(), entry.name.data() + entry.name.size());
  Typography::ScopedFont small_font(Typography::Role::Small);
  std::array<char, 96> meta{};
  *std::format_to_n(meta.data(), meta.size() - 1, "{} | LookType: {}",
                    entry.is_npc ? "NPC" : "Monster", entry.creature_outfit.lookType)
       .out = '\0';
  ImGui::TextColored(SC::MutedText(), "%s", meta.data());
  ImGui::EndTooltip();
}

} // namespace

void FindItemResultsView::reset() noexcept {
  selected_pos_ = -1;
  scroll_to_selection_ = pending_rmb_select_ = false;
  tooltip_card_.reset();
}
bool FindItemResultsView::shouldSuppressCanvasRightClick() const noexcept {
  return pending_rmb_select_ || (ImGui::GetCurrentContext() != nullptr &&
                                 ImGui::GetFrameCount() <= suppress_canvas_rmb_until_frame_);
}
void FindItemResultsView::setSelectedKey(Domain::Search::FindItemSelectionKey key) {
  selected_key_ = std::move(key);
  selected_pos_ = -1;
  scroll_to_selection_ = true;
}
const Services::Search::CatalogEntry *
FindItemResultsView::selectedEntry(const FindItemResultsViewContext &ctx) const noexcept {
  if (!ctx.entries || selected_pos_ < 0 ||
      static_cast<size_t>(selected_pos_) >= ctx.filtered_indices.size()) return nullptr;
  const size_t idx = ctx.filtered_indices[static_cast<size_t>(selected_pos_)];
  return (idx < ctx.entries->size()) ? &(*ctx.entries)[idx] : nullptr;
}

void FindItemResultsView::syncSelection(const FindItemResultsViewContext &ctx) {
  if (!ctx.entries || ctx.filtered_indices.empty()) {
    selected_pos_ = -1;
    selected_key_ = std::monostate{};
    return;
  }
  if (selected_pos_ >= 0 && static_cast<size_t>(selected_pos_) < ctx.filtered_indices.size()) {
    const size_t cur = ctx.filtered_indices[static_cast<size_t>(selected_pos_)];
    if (cur < ctx.entries->size() && (*ctx.entries)[cur].matchesSelection(selected_key_)) return;
  }
  if (Domain::Search::hasSelection(selected_key_)) {
    for (size_t pos = 0; pos < ctx.filtered_indices.size(); ++pos) {
      const size_t idx = ctx.filtered_indices[pos];
      if (idx < ctx.entries->size() && (*ctx.entries)[idx].matchesSelection(selected_key_)) {
        selected_pos_ = static_cast<int>(pos);
        return;
      }
    }
  }
  selected_pos_ = 0;
  const size_t first = ctx.filtered_indices.front();
  selected_key_ = (first < ctx.entries->size()) ? (*ctx.entries)[first].selectionKey()
                                                : Domain::Search::FindItemSelectionKey{};
}

void FindItemResultsView::selectPosition(const FindItemResultsViewContext &ctx, int pos,
                                         bool scroll_into_view) {
  if (!ctx.entries || ctx.filtered_indices.empty()) {
    selected_pos_ = -1;
    selected_key_ = std::monostate{};
    return;
  }
  selected_pos_ = std::clamp(pos, 0, static_cast<int>(ctx.filtered_indices.size()) - 1);
  const size_t idx = ctx.filtered_indices[static_cast<size_t>(selected_pos_)];
  if (idx < ctx.entries->size()) selected_key_ = (*ctx.entries)[idx].selectionKey();
  if (scroll_into_view) scroll_to_selection_ = true;
}
void FindItemResultsView::handleItemMouseInteraction(const FindItemResultsViewContext &ctx, int pos,
                                                     bool hovered, bool left_clicked,
                                                     FindItemViewEvent &out_event) {
  if (left_clicked) {
    if (selected_pos_ != pos) {
      selectPosition(ctx, pos, false);
      out_event = FindItemViewEvent::SelectionChanged;
    }
    tooltip_card_.onClick();
  }
  if (!hovered) return;
  if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
    selectPosition(ctx, pos, false);
    tooltip_card_.onClick();
    out_event = FindItemViewEvent::DoubleLeftActivate;
  } else if (ctx.options.allow_right_double_click &&
             ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Right)) {
    selectPosition(ctx, pos, false);
    tooltip_card_.onClick();
    pending_rmb_select_ = true;
    suppress_canvas_rmb_until_frame_ = ImGui::GetFrameCount() + 1;
  }
}

bool FindItemResultsView::handleNavigationKey(const FindItemResultsViewContext &ctx,
                                              bool allow_horizontal_and_ends) {
  if (!ctx.entries || ctx.filtered_indices.empty()) return false;
  syncSelection(ctx);
  const int count = static_cast<int>(ctx.filtered_indices.size());
  const int cur = std::clamp(selected_pos_, 0, count - 1);
  const int cols = ctx.options.grid_mode ? std::max(1, last_grid_columns_) : 1;
  const int page = std::max(1, last_page_rows_) * cols;
  std::optional<int> next;
  if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) next = cur - cols;
  else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) next = cur + cols;
  else if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true)) next = cur - page;
  else if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true)) next = cur + page;
  else if (allow_horizontal_and_ends && ctx.options.grid_mode && ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) next = cur - 1;
  else if (allow_horizontal_and_ends && ctx.options.grid_mode && ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) next = cur + 1;
  else if (allow_horizontal_and_ends && ImGui::IsKeyPressed(ImGuiKey_Home, false)) next = 0;
  else if (allow_horizontal_and_ends && ImGui::IsKeyPressed(ImGuiKey_End, false)) next = count - 1;
  if (!next.has_value()) return false;
  const int target = std::clamp(*next, 0, count - 1);
  if (target != selected_pos_) selectPosition(ctx, target, true);
  else scroll_to_selection_ = true;
  return true;
}

FindItemViewEvent FindItemResultsView::render(const FindItemResultsViewContext &ctx) {
  FindItemViewEvent event = FindItemViewEvent::None;
  // Fire double-right-click ONLY once RMB is released so MapPanel never sees a leaked release.
  if (pending_rmb_select_) {
    suppress_canvas_rmb_until_frame_ = ImGui::GetFrameCount() + 1;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
      pending_rmb_select_ = false;
      if (ctx.options.allow_right_double_click && selectedEntry(ctx) != nullptr) {
        return FindItemViewEvent::DoubleRightSelect;
      }
    }
  }

  const uint64_t epoch = ctx.client_data ? ctx.client_data->getCatalogEpoch() : 0u;
  if (ctx.results_revision != last_results_revision_ || ctx.client_data != last_client_data_ ||
      epoch != last_catalog_epoch_) {
    last_results_revision_ = ctx.results_revision;
    last_client_data_ = ctx.client_data;
    last_catalog_epoch_ = epoch;
    tooltip_card_.onListRebuilt();
    scroll_to_selection_ = true;
  }
  if (ctx.options.grid_mode != last_grid_mode_) {
    last_grid_mode_ = ctx.options.grid_mode;
    scroll_to_selection_ = true;
  }

  syncSelection(ctx);
  anim_elapsed_ms_ = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();
  if (!ctx.entries || ctx.filtered_indices.empty()) {
    tooltip_card_.reset();
    renderEmptyState();
    return event;
  }

  const PaletteSlotColors slot_colors = resolvePaletteSlotColors();
  const Services::Search::CatalogEntry *hovered_entry = nullptr;
  bool wheel_scrolled = false;
  if (ctx.options.grid_mode) {
    const int sp = Services::normalizePaletteGridSpacing(ctx.options.grid_spacing);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, static_cast<float>(sp)));
    if (ImGui::BeginChild("##FindItemGridScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
      wheel_scrolled = consumeChildWheelScroll(tooltip_card_);
      renderGridView(ctx, slot_colors, event, hovered_entry);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
  } else {
    renderListView(ctx, slot_colors, event, hovered_entry, wheel_scrolled);
  }
  renderHoverTooltip(ctx, slot_colors, hovered_entry, wheel_scrolled);
  return event;
}
void FindItemResultsView::renderEmptyState() const {
  if (ImGui::BeginChild("##FindItemEmptyState", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
    ImGui::Spacing();
    ImGui::Indent(12.0f);
    ImGui::TextColored(SC::MutedText(), ICON_FA_FILTER_CIRCLE_XMARK " No matching items");
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextColored(SC::MutedText(), "Try a different query or fewer filters.");
    ImGui::Unindent(12.0f);
  }
  ImGui::EndChild();
}
void FindItemResultsView::renderListView(const FindItemResultsViewContext &ctx,
                                         const PaletteSlotColors &slot_colors,
                                         FindItemViewEvent &out_event,
                                         const Services::Search::CatalogEntry *&hovered_out,
                                         bool &wheel_scrolled_out) {
  const int total = static_cast<int>(ctx.filtered_indices.size());
  const int spacing = Services::normalizePaletteGridSpacing(ctx.options.grid_spacing);
  const float slot_sz = kListIconSize + 2.0f * kPaletteSlotIconInset;
  const float row_h = std::max(slot_sz + static_cast<float>(spacing), ImGui::GetTextLineHeight() + 12.0f);
  const float pad_y = std::max(0.0f, (row_h - ImGui::GetTextLineHeight()) * 0.5f);
  constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                     ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY |
                                     ImGuiTableFlags_SizingFixedFit;

  ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(6.0f, 0.0f));
  if (ImGui::BeginTable("##FindItemListTable", 4, kFlags, ImVec2(0.0f, 0.0f))) {
    wheel_scrolled_out = consumeChildWheelScroll(tooltip_card_);
    ImGui::TableSetupColumn("Image", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize,
                            kListColImageW);
    ImGui::TableSetupColumn("SID", ImGuiTableColumnFlags_WidthFixed, kListColSidW);
    ImGui::TableSetupColumn("CID", ImGuiTableColumnFlags_WidthFixed, kListColCidW);
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();

    const float vis_h = std::max(row_h, ImGui::GetWindowHeight() - ImGui::GetCursorPosY());
    last_page_rows_ = std::max(1, static_cast<int>(std::floor(vis_h / row_h)));
    last_grid_columns_ = 1;
    if (scroll_to_selection_ && selected_pos_ >= 0 && selected_pos_ < total) {
      const float top = static_cast<float>(selected_pos_) * row_h;
      scrollRangeIntoView(top, top + row_h, vis_h);
      scroll_to_selection_ = false;
    }

    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImGuiListClipper clipper;
    clipper.Begin(total, row_h);
    while (clipper.Step()) {
      for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
        const size_t idx = ctx.filtered_indices[static_cast<size_t>(i)];
        if (idx >= ctx.entries->size()) continue;
        const auto &entry = (*ctx.entries)[idx];
        const bool selected = (i == selected_pos_);
        ImGui::PushID(i);
        ImGui::TableNextRow(ImGuiTableRowFlags_None, row_h);
        ImGui::TableSetColumnIndex(0);
        const ImVec2 cell_min = ImGui::GetCursorScreenPos();
        const float col_w = ImGui::GetColumnWidth();
        constexpr ImGuiSelectableFlags kSel = ImGuiSelectableFlags_SpanAllColumns |
                                              ImGuiSelectableFlags_AllowOverlap |
                                              ImGuiSelectableFlags_NoAutoClosePopups;
        const bool clicked = ImGui::Selectable("##row", selected, kSel, ImVec2(0.0f, row_h));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) hovered_out = &entry;
        handleItemMouseInteraction(ctx, i, hovered, clicked, out_event);

        const float sx = std::floor(cell_min.x + std::max(0.0f, (col_w - slot_sz) * 0.5f));
        const float sy = std::floor(cell_min.y + std::max(0.0f, (row_h - slot_sz) * 0.5f));
        const SlotVisuals vis = resolveSlotVisuals(ctx, entry, hovered, anim_elapsed_ms_);
        drawListSlotIcon(dl, ImVec2(sx, sy), ImVec2(sx + slot_sz, sy + slot_sz), vis,
                         ctx.options.show_brush_indicator, selected, hovered, slot_colors);
        ImGui::TableSetColumnIndex(1);
        drawIdCellText(entry.is_creature, entry.server_id, pad_y);
        ImGui::TableSetColumnIndex(2);
        drawIdCellText(entry.is_creature, entry.client_id, pad_y);
        ImGui::TableSetColumnIndex(3);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + pad_y);
        ImGui::TextUnformatted(entry.name.data(), entry.name.data() + entry.name.size());
        ImGui::PopID();
      }
    }
    ImGui::EndTable();
  }
  ImGui::PopStyleVar();
}

void FindItemResultsView::renderGridView(const FindItemResultsViewContext &ctx,
                                         const PaletteSlotColors &slot_colors,
                                         FindItemViewEvent &out_event,
                                         const Services::Search::CatalogEntry *&hovered_out) {
  const int total = static_cast<int>(ctx.filtered_indices.size());
  const int spacing = Services::normalizePaletteGridSpacing(ctx.options.grid_spacing);
  const float icon_sz =
      static_cast<float>(Services::normalizeSearchFinderTileSize(ctx.options.tile_size));
  const float cell_w = paletteGridCellWidth(icon_sz);
  const float cell_h = paletteGridCellHeight(icon_sz, ctx.options.show_labels);
  const float stride = cell_h + static_cast<float>(spacing);
  const int avail_w = std::max(1, static_cast<int>(std::floor(ImGui::GetContentRegionAvail().x)));
  const JustifiedGridLayout layout =
      computeJustifiedGridColumns(avail_w, static_cast<int>(std::lround(cell_w)), spacing);
  const int cols = layout.columns;
  last_grid_columns_ = cols;
  const float vis_h = std::max(stride, ImGui::GetWindowHeight());
  last_page_rows_ = std::max(1, static_cast<int>(std::floor(vis_h / stride)));
  if (scroll_to_selection_ && selected_pos_ >= 0 && selected_pos_ < total) {
    const float top = static_cast<float>(selected_pos_ / cols) * stride;
    scrollRangeIntoView(top, top + cell_h, vis_h);
    scroll_to_selection_ = false;
  }

  const float start_x = ImGui::GetCursorPosX();
  const ImVec2 win_min = ImGui::GetWindowPos();
  const ImVec2 win_max(win_min.x + ImGui::GetWindowSize().x, win_min.y + ImGui::GetWindowSize().y);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                      ImVec2(static_cast<float>(spacing), static_cast<float>(spacing)));
  ImGuiListClipper clipper;
  clipper.Begin((total + cols - 1) / cols, stride);
  while (clipper.Step()) {
    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
      const float row_y = ImGui::GetCursorPosY();
      const int r_start = row * cols;
      const int r_end = std::min(r_start + cols, total);
      for (int i = r_start; i < r_end; ++i) {
        const size_t idx = ctx.filtered_indices[static_cast<size_t>(i)];
        if (idx >= ctx.entries->size()) continue;
        const auto &entry = (*ctx.entries)[idx];
        ImGui::SetCursorPos(
            ImVec2(start_x + static_cast<float>(justifiedColumnX(layout, i - r_start)), row_y));
        ImGui::PushID(i);
        const ImVec2 c_min = ImGui::GetCursorScreenPos();
        const ImVec2 c_max(c_min.x + cell_w, c_min.y + cell_h);
        ImGui::InvisibleButton("##slot", ImVec2(cell_w, cell_h));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) hovered_out = &entry;
        handleItemMouseInteraction(ctx, i, hovered, ImGui::IsItemClicked(ImGuiMouseButton_Left),
                                   out_event);
        const SlotVisuals vis = resolveSlotVisuals(ctx, entry, hovered, anim_elapsed_ms_);
        renderGridSlot(dl,
                       {.cellMin = c_min, .cellMax = c_max, .iconSize = icon_sz,
                        .preview = &vis.preview, .label = entry.name, .dogEarCategory = vis.dog_ear,
                        .indicator = vis.indicator, .showLabels = ctx.options.show_labels,
                        .showDogEar = ctx.options.show_brush_indicator,
                        .showDecayBadge = vis.show_decay, .selected = (i == selected_pos_),
                        .hovered = hovered},
                       slot_colors);
        ImGui::PopID();
      }
    }
  }
  ImGui::PopStyleVar();
  if (hovered_out != nullptr) renderGridHoverPill(*hovered_out, win_min, win_max);
}

void FindItemResultsView::renderGridHoverPill(const Services::Search::CatalogEntry &entry,
                                              ImVec2 win_min, ImVec2 win_max) const {
  std::array<char, 256> buf{};
  const auto res = entry.is_creature
      ? std::format_to_n(buf.data(), buf.size() - 1, "SID: -   CID: -   {}", entry.name)
      : std::format_to_n(buf.data(), buf.size() - 1, "SID: {}   CID: {}   {}",
                         entry.server_id, entry.client_id, entry.name);
  *res.out = '\0';
  Typography::ScopedFont small_font(Typography::Role::Small);
  const ImVec2 text_sz = ImGui::CalcTextSize(buf.data(), res.out);
  constexpr float kPadX = 9.0f, kPadY = 5.0f, kMargin = 8.0f;
  const float pill_w =
      std::min(std::max(40.0f, (win_max.x - win_min.x) - kMargin * 2.0f), text_sz.x + kPadX * 2.0f);
  const float pill_h = text_sz.y + kPadY * 2.0f;
  const bool flip_top = (ImGui::GetMousePos().y > win_max.y - pill_h - 24.0f);
  const ImVec2 p_min(std::floor(win_min.x + kMargin),
                     std::floor(flip_top ? (win_min.y + kMargin) : (win_max.y - pill_h - kMargin)));
  const ImVec2 p_max(p_min.x + pill_w, p_min.y + pill_h);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
  bg.w = std::max(bg.w, 0.94f);
  dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(bg), 4.0f);
  dl->AddRect(p_min, p_max, ImGui::GetColorU32(ImGuiCol_Border), 4.0f, 0, 1.0f);
  dl->PushClipRect(ImVec2(p_min.x + kPadX, p_min.y), ImVec2(p_max.x - kPadX, p_max.y), true);
  dl->AddText(ImVec2(p_min.x + kPadX, std::floor(p_min.y + kPadY)),
              ImGui::ColorConvertFloat4ToU32(SC::TextPrimary()), buf.data(), res.out);
  dl->PopClipRect();
}

void FindItemResultsView::renderHoverTooltip(const FindItemResultsViewContext &ctx,
                                             const PaletteSlotColors &slot_colors,
                                             const Services::Search::CatalogEntry *hovered_entry,
                                             bool wheel_scrolled) {
  const double now_sec = ImGui::GetTime();
  if (!ctx.options.tooltips_enabled || !hovered_entry || wheel_scrolled) {
    static_cast<void>(
        tooltip_card_.updateHoverTarget(nullptr, 0, now_sec, ctx.options.tooltip_delay_ms));
    return;
  }
  const Brushes::IBrush *brush = nullptr;
  uint16_t raw_id = 0;
  if (!hovered_entry->is_creature) {
    if (hovered_entry->server_id == 0 || hovered_entry->server_id > 0xFFFFu) return;
    raw_id = static_cast<uint16_t>(hovered_entry->server_id);
  } else {
    brush = ctx.brush_registry
                ? ctx.brush_registry->getBrushForCreature(hovered_entry->name, hovered_entry->is_npc)
                : nullptr;
    if (!brush) {
      static_cast<void>(
          tooltip_card_.updateHoverTarget(nullptr, 0, now_sec, ctx.options.tooltip_delay_ms));
      drawCreatureFallbackTooltip(*hovered_entry);
      return;
    }
  }
  if (tooltip_card_.updateHoverTarget(brush, raw_id, now_sec, ctx.options.tooltip_delay_ms)) {
    tooltip_card_.renderTooltip({.brush = brush, .rawItemId = raw_id,
                                 .brushRegistry = ctx.brush_registry, .clientData = ctx.client_data,
                                 .technicalItems = ctx.technical_items, .spriteManager = ctx.sprite_manager,
                                 .uiAnimationMode = ctx.options.animation_mode,
                                 .tileSize = ctx.options.tooltip_tile_size, .elapsedMs = anim_elapsed_ms_,
                                 .nowSeconds = now_sec, .isLightTheme = slot_colors.isLightTheme});
  }
}

} // namespace MapEditor::UI::Widgets::Search
