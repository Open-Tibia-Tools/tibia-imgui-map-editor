#include "UI/Dialogs/Replace/ReplaceItemGridWidget.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Replace/ReplaceGridSlotVisuals.h"
#include "UI/Dialogs/Replace/ReplaceSimilarityBadges.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/HashUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;

template <typename T, typename ExtractFn>
[[nodiscard]] uint64_t sampleSpanHash(std::span<const T> data,
                                      ExtractFn &&extract) noexcept {
  uint64_t h = MapEditor::Utils::fnv1a64Mix(
      MapEditor::Utils::kFnv64OffsetBasis, data.size());
  if (data.empty()) {
    return h;
  }
  constexpr size_t kMaxSamples = 32u;
  const size_t stride =
      data.size() <= kMaxSamples
          ? 1u
          : std::max<size_t>(1u, data.size() / kMaxSamples);
  for (size_t i = 0u; i < data.size(); i += stride) {
    h = MapEditor::Utils::fnv1a64Mix(h, extract(data[i]));
  }
  return MapEditor::Utils::fnv1a64Mix(h, extract(data.back()));
}

[[nodiscard]] bool matchesNumericText(uint32_t value, std::string_view q) {
  std::array<char, 24> buf{};
  const auto res = std::format_to_n(buf.data(), buf.size() - 1u, "{}", value);
  return MapEditor::Utils::containsInsensitive(
      std::string_view(buf.data(), static_cast<size_t>(res.out - buf.data())),
      q);
}

[[nodiscard]] bool matchesItemFilter(uint16_t item_id,
                                     const Domain::ItemType *type,
                                     std::string_view q) {
  if (q.empty()) return true;
  if (matchesNumericText(item_id, q)) return true;
  if (!type) return false;
  if (type->client_id > 0u && matchesNumericText(type->client_id, q)) {
    return true;
  }
  return !type->name.empty() &&
         MapEditor::Utils::containsInsensitive(type->name, q);
}

[[nodiscard]] bool matchesBrushFilter(const Brushes::IBrush *brush,
                                      const Domain::ItemDefinitionStore *store,
                                      std::string_view q) {
  if (!brush) return false;
  if (q.empty()) return true;
  if (MapEditor::Utils::containsInsensitive(brush->getName(), q)) return true;
  if (const std::string_view cat = brushCategoryLabel(brush->getType());
      !cat.empty() && MapEditor::Utils::containsInsensitive(cat, q)) {
    return true;
  }
  const uint16_t pid = brush->getPreviewItemId();
  return pid != 0u &&
         matchesItemFilter(
             pid, store ? store->getItemTypeByServerId(pid) : nullptr, q);
}

} // namespace

bool ReplaceItemGridWidget::CacheFingerprint::matches(
    uint8_t in_mode, const void *in_ptr, size_t in_size, uint64_t in_hash,
    uint64_t in_cat_epoch, uint64_t in_brush_epoch,
    Services::PaletteSortKey in_key, Services::PaletteSortDirection in_dir,
    std::string_view in_filter) const noexcept {
  return mode == in_mode && data_ptr == in_ptr && source_size == in_size &&
         sample_hash == in_hash && catalog_epoch == in_cat_epoch &&
         brush_epoch == in_brush_epoch && sort_key == in_key &&
         sort_dir == in_dir && filter_text == in_filter;
}

void ReplaceItemGridWidget::reset() noexcept {
  cache_valid_ = false;
  entries_.clear();
  entry_item_ids_.clear();
  selection_.reset();
  active_drag_row_ = -1;
  tooltip_card_.reset();
}

void ReplaceItemGridWidget::finalizeSyncedEntries(
    const ReplaceGridToolbarState &toolbar, bool is_brush_mode,
    const std::vector<uint16_t> &prev_selected_ids, uint16_t prev_anchor_id) {
  if (toolbar.sort_key != Services::PaletteSortKey::Default) {
    const bool asc =
        (toolbar.sort_dir == Services::PaletteSortDirection::Ascending);
    std::stable_sort(
        entries_.begin(), entries_.end(),
        [&](const FilteredEntry &a, const FilteredEntry &b) {
          int cmp = 0;
          if (toolbar.sort_key == Services::PaletteSortKey::ById) {
            const uint32_t ia = a.item_id;
            const uint32_t ib = b.item_id;
            cmp = (ia < ib) ? -1 : (ia > ib ? 1 : 0);
          } else {
            cmp = MapEditor::Utils::compareIgnoreCaseAscii(a.label, b.label);
            if (cmp == 0 && !is_brush_mode) {
              cmp = (a.item_id < b.item_id) ? -1
                                            : (a.item_id > b.item_id ? 1 : 0);
            }
          }
          return asc ? (cmp < 0) : (cmp > 0);
        });
  }

  entry_item_ids_.clear();
  entry_item_ids_.reserve(entries_.size());
  for (const auto &e : entries_) {
    entry_item_ids_.push_back(e.item_id);
  }

  if (is_brush_mode) {
    selection_.reset();
  } else {
    selection_.rebuildForItemCount(entries_.size(), entry_item_ids_,
                                   prev_selected_ids, prev_anchor_id);
  }
  tooltip_card_.onListRebuilt();
}

bool ReplaceItemGridWidget::prepareSyncCache(
    uint8_t mode, const void *data_ptr, size_t source_size,
    uint64_t sample_hash, const ReplaceDialogRenderContext &ctx,
    const ReplaceGridToolbarState &toolbar, std::string_view query,
    bool &preserve_selection_out) {
  if (cache_valid_ &&
      fingerprint_.matches(mode, data_ptr, source_size, sample_hash,
                           ctx.catalog_epoch, ctx.brush_epoch, toolbar.sort_key,
                           toolbar.sort_dir, query)) {
    preserve_selection_out = false;
    return false;
  }
  preserve_selection_out = cache_valid_ && fingerprint_.mode == mode &&
                           fingerprint_.catalog_epoch == ctx.catalog_epoch &&
                           mode != 3u;
  fingerprint_ = {mode,             data_ptr,         source_size,
                  sample_hash,      ctx.catalog_epoch, ctx.brush_epoch,
                  toolbar.sort_key, toolbar.sort_dir, std::string(query)};
  cache_valid_ = true;
  entries_.clear();
  entries_.reserve(source_size);
  return true;
}

void ReplaceItemGridWidget::syncItemEntries(
    const ReplaceDialogRenderContext &ctx,
    const ReplaceGridToolbarState &toolbar,
    std::span<const uint16_t> item_ids, uint64_t source_epoch) {
  const std::string_view q =
      MapEditor::Utils::trimAsciiWhitespace(toolbar.filterText());
  const uint64_t hash = MapEditor::Utils::fnv1a64Mix(
      sampleSpanHash(item_ids,
                     [](uint16_t id) noexcept { return uint64_t{id}; }),
      source_epoch);
  std::vector<uint16_t> prev_selected;
  uint16_t prev_anchor_id = 0u;
  if (selection_.selectedCount() > 0u) {
    selection_.collectSelectedIds(entry_item_ids_, prev_selected);
    const int anch = selection_.anchor();
    if (anch >= 0 && static_cast<size_t>(anch) < entry_item_ids_.size()) {
      prev_anchor_id = entry_item_ids_[static_cast<size_t>(anch)];
    }
  }
  bool preserve_selection = false;
  if (!prepareSyncCache(1u, item_ids.data(), item_ids.size(), hash, ctx,
                        toolbar, q, preserve_selection)) {
    return;
  }
  if (!preserve_selection) {
    prev_selected.clear();
    prev_anchor_id = 0u;
  }
  for (const uint16_t id : item_ids) {
    if (id == 0u) continue;
    const Domain::ItemType *t =
        ctx.item_store ? ctx.item_store->getItemTypeByServerId(id) : nullptr;
    if (matchesItemFilter(id, t, q)) {
      entries_.push_back(
          {id, Core::InvalidBrushId, {}, false, formatRawDisplayName(id, t)});
    }
  }
  finalizeSyncedEntries(toolbar, false, prev_selected, prev_anchor_id);
}

void ReplaceItemGridWidget::syncMatchEntries(
    const ReplaceDialogRenderContext &ctx,
    const ReplaceGridToolbarState &toolbar,
    std::span<const Domain::Replace::SimilarItemMatch> matches) {
  const std::string_view q =
      MapEditor::Utils::trimAsciiWhitespace(toolbar.filterText());
  const uint64_t hash = sampleSpanHash(
      matches, [](const Domain::Replace::SimilarItemMatch &m) noexcept {
        const auto qf = [](float v) noexcept {
          return static_cast<uint64_t>(
              std::clamp(std::lround(v * 1000.0f), 0L, 4095L));
        };
        const uint64_t hi = uint64_t{m.item_id} | (qf(m.score) << 16u) |
                            (qf(m.match_score) << 28u) |
                            (qf(m.affinity_multiplier) << 40u) |
                            (uint64_t{m.has_breakdown ? 1u : 0u} << 52u);
        return MapEditor::Utils::fnv1a64Mix(
            hi, (qf(m.shape_score) << 16u) | qf(m.color_score));
      });
  std::vector<uint16_t> prev_selected;
  uint16_t prev_anchor_id = 0u;
  if (selection_.selectedCount() > 0u) {
    selection_.collectSelectedIds(entry_item_ids_, prev_selected);
    const int anch = selection_.anchor();
    if (anch >= 0 && static_cast<size_t>(anch) < entry_item_ids_.size()) {
      prev_anchor_id = entry_item_ids_[static_cast<size_t>(anch)];
    }
  }
  bool preserve_selection = false;
  if (!prepareSyncCache(2u, matches.data(), matches.size(), hash, ctx, toolbar,
                        q, preserve_selection)) {
    return;
  }
  if (!preserve_selection) {
    prev_selected.clear();
    prev_anchor_id = 0u;
  }
  for (const auto &m : matches) {
    if (m.item_id == 0u) continue;
    const Domain::ItemType *t =
        ctx.item_store ? ctx.item_store->getItemTypeByServerId(m.item_id)
                       : nullptr;
    if (matchesItemFilter(m.item_id, t, q)) {
      entries_.push_back({m.item_id, Core::InvalidBrushId, m, true,
                          formatRawDisplayName(m.item_id, t)});
    }
  }
  finalizeSyncedEntries(toolbar, false, prev_selected, prev_anchor_id);
}

void ReplaceItemGridWidget::syncBrushEntries(
    const ReplaceDialogRenderContext &ctx,
    const ReplaceGridToolbarState &toolbar,
    std::span<const Core::BrushId> brush_ids) {
  const std::string_view q =
      MapEditor::Utils::trimAsciiWhitespace(toolbar.filterText());
  const uint64_t hash = sampleSpanHash(
      brush_ids, [](Core::BrushId bid) noexcept { return uint64_t{bid}; });
  bool preserve_selection = false;
  if (!prepareSyncCache(3u, brush_ids.data(), brush_ids.size(), hash, ctx,
                        toolbar, q, preserve_selection)) {
    return;
  }
  if (ctx.brush_registry) {
    for (const Core::BrushId bid : brush_ids) {
      if (bid == Core::InvalidBrushId) {
        continue;
      }
      const Brushes::IBrush *b = ctx.brush_registry->getBrushById(bid);
      if (matchesBrushFilter(b, ctx.item_store, q)) {
        entries_.push_back(
            {b->getPreviewItemId(), bid, {}, false, b->getName()});
      }
    }
  }
  finalizeSyncedEntries(toolbar, true, {}, 0u);
}

void ReplaceItemGridWidget::handleItemDragDropSource(
    int index, int row, const FilteredEntry &entry,
    const ReplaceDialogRenderContext &ctx) {
  if (!ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
    return;
  }
  active_drag_row_ = row;
  selection_.onDragStarted(index);
  selection_.collectSelectedIds(entry_item_ids_, drag_ids_scratch_,
                                kMaxReplaceDragItems);
  if (drag_ids_scratch_.empty() && entry.item_id != 0u) {
    drag_ids_scratch_.push_back(entry.item_id);
  }
  const ReplaceItemDragPayload payload =
      makeReplaceItemDragPayload(drag_ids_scratch_);
  ImGui::SetDragDropPayload(kReplaceItemDragPayloadType, &payload,
                            sizeof(payload));
  renderMultiItemDragPreview(ctx, drag_ids_scratch_, entry.label);
  ImGui::EndDragDropSource();
}

void ReplaceItemGridWidget::handleBrushDragDropSource(
    int row, const Brushes::IBrush *brush,
    const ReplaceDialogRenderContext &ctx,
    std::span<const uint16_t> drag_scope_filter_sorted) {
  if (!brush ||
      !ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
    return;
  }
  active_drag_row_ = row;
  collectBrushOwnedItemIds(brush, drag_scope_filter_sorted, drag_ids_scratch_);
  if (drag_ids_scratch_.size() > kMaxReplaceDragItems) {
    drag_ids_scratch_.resize(kMaxReplaceDragItems);
  }
  if (!drag_ids_scratch_.empty()) {
    const ReplaceItemDragPayload payload =
        makeReplaceItemDragPayload(drag_ids_scratch_);
    ImGui::SetDragDropPayload(kReplaceItemDragPayloadType, &payload,
                              sizeof(payload));
  }
  renderBrushDragPreview(ctx, brush, drag_ids_scratch_.size(),
                         !drag_scope_filter_sorted.empty());
  ImGui::EndDragDropSource();
}

void ReplaceItemGridWidget::renderItemContextMenu(
    int index, const FilteredEntry &entry, const GridActionContext &action_ctx,
    ReplaceActionList *actions_out) {
  if (!actions_out || !ImGui::BeginPopupContextItem("##grid_slot_ctx")) {
    return;
  }
  tooltip_card_.onClickItem(entry.item_id);
  if (!selection_.isSelected(static_cast<size_t>(index))) {
    selection_.selectOnly(index);
  }
  selection_.collectSelectedIds(entry_item_ids_, drag_ids_scratch_);
  if (drag_ids_scratch_.empty() && entry.item_id != 0u) {
    drag_ids_scratch_.push_back(entry.item_id);
  }
  const bool has_ids = !drag_ids_scratch_.empty();
  if (action_ctx.selected_rule_row.has_value()) {
    if (ImGui::MenuItem(ICON_FA_ARROW_RIGHT " Add to selected rule (THEN)",
                        nullptr, false, has_ids)) {
      actions_out->push_back(AddTargetsToRuleAction{
          .row = *action_ctx.selected_rule_row,
          .item_ids = drag_ids_scratch_,
      });
    }
  } else if (action_ctx.mode == GridActionContext::Mode::SuggestionTargets) {
    ImGui::MenuItem(ICON_FA_ARROW_RIGHT " Add to selected rule (THEN)", nullptr,
                    false, false);
    Utils::SetTooltipOnHover("Select a rule row first",
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }
  if (ImGui::MenuItem(ICON_FA_PLUS " Add as new rule (IF FOUND)", nullptr,
                      false, has_ids)) {
    actions_out->push_back(AddRuleSourcesAction{drag_ids_scratch_});
  }
  ImGui::EndPopup();
}

void ReplaceItemGridWidget::renderHoverTooltip(
    const ReplaceDialogRenderContext &ctx, const PaletteSlotColors &slot_colors,
    const FilteredEntry *hovered_entry, bool wheel_scrolled,
    int64_t anim_elapsed_ms) {
  const double now_sec = ImGui::GetTime();
  if (!ctx.tooltips_enabled || !hovered_entry || wheel_scrolled ||
      ImGui::GetDragDropPayload() != nullptr ||
      ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
    static_cast<void>(tooltip_card_.updateHoverTarget(nullptr, 0u, now_sec,
                                                      ctx.tooltip_delay_ms));
    return;
  }
  const Brushes::IBrush *brush =
      (hovered_entry->brush_id != Core::InvalidBrushId && ctx.brush_registry)
          ? ctx.brush_registry->getBrushById(hovered_entry->brush_id)
          : nullptr;
  const uint16_t raw_id = brush ? uint16_t{0u} : hovered_entry->item_id;
  if (!tooltip_card_.updateHoverTarget(brush, raw_id, now_sec,
                                       ctx.tooltip_delay_ms)) {
    return;
  }

  if (ctx.client_data) {
    TooltipFooterBanner banner =
        hovered_entry->has_score
            ? buildSimilarityTooltipBanner(ctx, hovered_entry->match)
            : TooltipFooterBanner{};
    tooltip_card_.renderTooltip({
        .brush = brush,
        .rawItemId = raw_id,
        .brushRegistry = ctx.brush_registry,
        .clientData = ctx.client_data,
        .technicalItems = ctx.technical_items,
        .spriteManager = ctx.sprite_manager,
        .uiAnimationMode = ctx.ui_animation_mode,
        .tileSize = ctx.tooltip_tile_size,
        .elapsedMs = anim_elapsed_ms,
        .nowSeconds = now_sec,
        .isLightTheme = slot_colors.isLightTheme,
        .footer_banner = std::move(banner),
    });
  } else {
    renderFallbackTooltip(ctx, hovered_entry->item_id, brush,
                          hovered_entry->has_score ? &hovered_entry->match
                                                   : nullptr);
  }
}

void ReplaceItemGridWidget::renderEntriesGrid(
    const char *child_id, const ReplaceDialogRenderContext &ctx,
    const ReplaceGridToolbarState &toolbar, const EntriesGridOptions &opts,
    std::string_view empty_message, uint16_t *clicked_item_out,
    Core::BrushId *selected_brush_id_in_out, ReplaceActionList *actions_out,
    const GridActionContext &action_ctx,
    std::span<const uint16_t> drag_scope_filter_sorted,
    bool *reset_filter_clicked_out, const char *reset_filter_label) {
  const bool is_brush_mode = opts.is_brush_mode;
  const bool show_score_chips = opts.show_score_chips;
  const bool allow_drag = opts.allow_drag;
  const int spacing =
      Services::normalizePaletteGridSpacing(toolbar.grid_spacing);
  const float icon_sz =
      static_cast<float>(normalizeReplaceTileSize(toolbar.tile_size));
  const float cell_w = paletteGridCellWidth(icon_sz);
  const float slot_h = cell_w;
  const bool reserve_score_strip = !is_brush_mode && show_score_chips;
  const float score_strip_h =
      reserve_score_strip ? similarityScoreStripHeight() : 0.0f;
  const float label_h = toolbar.show_labels ? paletteGridLabelHeight() : 0.0f;
  const float cell_h = slot_h + score_strip_h + label_h;
  const float stride = cell_h + static_cast<float>(spacing);
  const PaletteSlotColors slot_colors = resolvePaletteSlotColors();
  const int64_t anim_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count();
  const FilteredEntry *hovered_entry = nullptr;
  bool wheel_scrolled = false;

  const bool show_sel_bar = !is_brush_mode && selection_.hasMultiSelection();
  const float sel_bar_reserve =
      show_sel_bar
          ? (ImGui::GetFrameHeight() + 6.0f + ImGui::GetStyle().ItemSpacing.y)
          : 0.0f;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                      ImVec2(0.0f, static_cast<float>(spacing)));
  if (ImGui::BeginChild(child_id, ImVec2(0.0f, -sel_bar_reserve),
                        ImGuiChildFlags_Borders)) {
    const ImGuiIO &io = ImGui::GetIO();
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
        (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f)) {
      tooltip_card_.onWheel();
      wheel_scrolled = true;
    }

    if (!is_brush_mode && !entries_.empty() &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
        !io.WantTextInput &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) && io.KeyCtrl &&
        !io.KeyAlt && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
      selection_.selectAll();
    }

    if (entries_.empty()) {
      ImGui::Spacing();
      ImGui::Indent(10.0f);
      {
        Typography::ScopedFont small_font(Typography::Role::Small);
        ImGui::PushTextWrapPos(
            std::max(120.0f, ImGui::GetContentRegionAvail().x - 10.0f));
        ImGui::TextColored(SC::MutedText(), "%.*s",
                           static_cast<int>(empty_message.size()),
                           empty_message.data());
        ImGui::PopTextWrapPos();
        if (reset_filter_clicked_out && reset_filter_label &&
            reset_filter_label[0] != '\0') {
          ImGui::Spacing();
          ImGui::PushStyleColor(ImGuiCol_Button, SC::BadgeBg(SC::INFO));
          ImGui::PushStyleColor(ImGuiCol_Text, SC::InfoText());
          if (ImGui::Button(reset_filter_label)) {
            *reset_filter_clicked_out = true;
          }
          ImGui::PopStyleColor(2);
        }
      }
      ImGui::Unindent(10.0f);
    } else {
      const int total = static_cast<int>(entries_.size());
      const int avail_w = std::max(
          1, static_cast<int>(std::floor(ImGui::GetContentRegionAvail().x)));
      const JustifiedGridLayout layout = computeJustifiedGridColumns(
          avail_w, static_cast<int>(std::lround(cell_w)), spacing);
      const int cols = layout.columns;
      const int total_rows = (total + cols - 1) / cols;
      const float start_x = ImGui::GetCursorPosX();
      ImDrawList *dl = ImGui::GetWindowDrawList();

      const ImGuiPayload *active_payload = ImGui::GetDragDropPayload();
      if (!active_payload ||
          !active_payload->IsDataType(kReplaceItemDragPayloadType)) {
        active_drag_row_ = -1;
      }

      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                          ImVec2(static_cast<float>(spacing),
                                 static_cast<float>(spacing)));
      ImGuiListClipper clipper;
      clipper.Begin(total_rows, stride);
      if (active_drag_row_ >= 0 && active_drag_row_ < total_rows) {
        clipper.IncludeItemByIndex(active_drag_row_);
      }
      while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
          const float row_y = ImGui::GetCursorPosY();
          const int r_start = row * cols;
          const int r_end = std::min(r_start + cols, total);
          for (int i = r_start; i < r_end; ++i) {
            const FilteredEntry &entry = entries_[static_cast<size_t>(i)];
            const Brushes::IBrush *entry_brush =
                (is_brush_mode && entry.brush_id != Core::InvalidBrushId &&
                 ctx.brush_registry)
                    ? ctx.brush_registry->getBrushById(entry.brush_id)
                    : nullptr;
            ImGui::SetCursorPos(ImVec2(
                start_x +
                    static_cast<float>(justifiedColumnX(layout, i - r_start)),
                row_y));
            ImGui::PushID(i);
            const ImVec2 c_min = ImGui::GetCursorScreenPos();
            const ImVec2 c_max(c_min.x + cell_w, c_min.y + cell_h);

            ImGui::InvisibleButton("##grid_slot", ImVec2(cell_w, cell_h));
            const bool hovered = ImGui::IsItemHovered();
            if (hovered) hovered_entry = &entry;

            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
              if (is_brush_mode) {
                if (selected_brush_id_in_out) {
                  *selected_brush_id_in_out = entry.brush_id;
                }
                tooltip_card_.onClick(entry_brush);
              } else if (selection_.handleMouseDown(i, io.KeyCtrl,
                                                    io.KeyShift)) {
                tooltip_card_.onClickItem(entry.item_id);
                if (clicked_item_out) *clicked_item_out = entry.item_id;
              }
            }
            if (!is_brush_mode && actions_out && hovered && !io.KeyCtrl &&
                !io.KeyShift && entry.item_id != 0u &&
                ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
              tooltip_card_.onClickItem(entry.item_id);
              if (action_ctx.mode == GridActionContext::Mode::LibrarySources) {
                actions_out->push_back(AddRuleSourcesAction{{entry.item_id}});
              } else if (action_ctx.selected_rule_row.has_value()) {
                actions_out->push_back(AddTargetsToRuleAction{
                    .row = *action_ctx.selected_rule_row,
                    .item_ids = {entry.item_id},
                });
              }
            }
            if (!is_brush_mode) {
              renderItemContextMenu(i, entry, action_ctx, actions_out);
            }

            if (is_brush_mode && allow_drag) {
              handleBrushDragDropSource(row, entry_brush, ctx,
                                        drag_scope_filter_sorted);
            } else if (!is_brush_mode && allow_drag) {
              handleItemDragDropSource(i, row, entry, ctx);
            }

            const bool selected =
                is_brush_mode
                    ? (selected_brush_id_in_out &&
                       *selected_brush_id_in_out != Core::InvalidBrushId &&
                       *selected_brush_id_in_out == entry.brush_id)
                    : selection_.isSelected(static_cast<size_t>(i));
            const ReplaceGridSlotVisuals vis = resolveReplaceGridSlotVisuals(
                ctx, entry.item_id, entry_brush, hovered, anim_ms);
            const ImVec2 slot_max =
                reserve_score_strip ? ImVec2(c_max.x, c_min.y + slot_h) : c_max;
            renderGridSlot(
                dl,
                {.cellMin = c_min,
                 .cellMax = slot_max,
                 .iconSize = icon_sz,
                 .preview = &vis.preview,
                 .label = entry.label,
                 .dogEarCategory = vis.dog_ear,
                 .indicator = vis.indicator,
                 .showLabels = !reserve_score_strip && toolbar.show_labels,
                 .showDogEar = toolbar.show_brush_indicator,
                 .showDecayBadge = vis.show_decay,
                 .selected = selected,
                 .hovered = hovered},
                slot_colors);
            if (!is_brush_mode && selected && selection_.hasMultiSelection()) {
              drawMultiSelectSlotOverlay(dl, c_min,
                                         ImVec2(c_max.x, c_min.y + slot_h));
            }
            if (reserve_score_strip) {
              const float score_y0 = c_min.y + slot_h;
              const float score_y1 = score_y0 + score_strip_h;
              if (entry.has_score && entry.match.score >= 0.0f) {
                drawSimilarityScoreCaption(dl, ImVec2(c_min.x, score_y0),
                                           ImVec2(c_max.x, score_y1),
                                           entry.match.score);
              }
              if (toolbar.show_labels) {
                drawReplaceGridCaptionLabel(dl, c_min.x, c_max.x, score_y1,
                                            c_max.y, entry.label, slot_colors);
              }
            }
            ImGui::PopID();
          }
        }
      }
      ImGui::PopStyleVar();
    }

    if (!is_brush_mode) {
      if (const auto collapsed = selection_.commitPendingMouseUpIfReleased(
              ImGui::IsMouseDown(ImGuiMouseButton_Left));
          collapsed.has_value() &&
          static_cast<size_t>(*collapsed) < entry_item_ids_.size()) {
        const uint16_t item_id =
            entry_item_ids_[static_cast<size_t>(*collapsed)];
        tooltip_card_.onClickItem(item_id);
        if (clicked_item_out) {
          *clicked_item_out = item_id;
        }
      }
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();

  if (show_sel_bar) {
    selection_.renderActionBar(entry_item_ids_, action_ctx, actions_out);
  }
  renderHoverTooltip(ctx, slot_colors, hovered_entry, wheel_scrolled, anim_ms);
}

void ReplaceItemGridWidget::renderItems(const char *child_id,
                                        const ReplaceDialogRenderContext &ctx,
                                        const ReplaceGridToolbarState &toolbar,
                                        std::span<const uint16_t> item_ids,
                                        bool allow_drag,
                                        std::string_view empty_message,
                                        uint16_t *clicked_item_out,
                                        ReplaceActionList *actions_out,
                                        GridActionContext action_ctx,
                                        uint64_t source_epoch) {
  syncItemEntries(ctx, toolbar, item_ids, source_epoch);
  renderEntriesGrid(child_id, ctx, toolbar,
                    {.is_brush_mode = false,
                     .show_score_chips = false,
                     .allow_drag = allow_drag},
                    empty_message, clicked_item_out, nullptr, actions_out,
                    action_ctx, {}, nullptr, nullptr);
}

void ReplaceItemGridWidget::renderMatches(
    const char *child_id, const ReplaceDialogRenderContext &ctx,
    const ReplaceGridToolbarState &toolbar,
    std::span<const Domain::Replace::SimilarItemMatch> matches,
    bool show_score_chips, bool allow_drag, std::string_view empty_message,
    uint16_t *clicked_item_out, ReplaceActionList *actions_out,
    GridActionContext action_ctx) {
  syncMatchEntries(ctx, toolbar, matches);
  renderEntriesGrid(child_id, ctx, toolbar,
                    {.is_brush_mode = false,
                     .show_score_chips = show_score_chips,
                     .allow_drag = allow_drag},
                    empty_message, clicked_item_out, nullptr, actions_out,
                    action_ctx, {}, nullptr, nullptr);
}

void ReplaceItemGridWidget::renderBrushes(
    const char *child_id, const ReplaceDialogRenderContext &ctx,
    const ReplaceGridToolbarState &toolbar,
    std::span<const Core::BrushId> brush_ids, std::string_view empty_message,
    Core::BrushId *selected_brush_id_in_out,
    std::span<const uint16_t> drag_scope_filter_sorted,
    bool *reset_filter_clicked_out, const char *reset_filter_label) {
  syncBrushEntries(ctx, toolbar, brush_ids);
  renderEntriesGrid(child_id, ctx, toolbar,
                    {.is_brush_mode = true,
                     .show_score_chips = false,
                     .allow_drag = true},
                    empty_message, nullptr, selected_brush_id_in_out, nullptr,
                    GridActionContext::librarySources(),
                    drag_scope_filter_sorted, reset_filter_clicked_out,
                    reset_filter_label);
}

} // namespace MapEditor::UI::Dialogs
