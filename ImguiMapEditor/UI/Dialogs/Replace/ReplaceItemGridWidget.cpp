#include "UI/Dialogs/Replace/ReplaceItemGridWidget.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <imgui.h>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;

constexpr std::array<int, 5> kTileSizePresets{32, 48, 64, 96, 128};
constexpr std::array<std::pair<int, const char *>, 3> kSpacingPresets{{
    {2, "Compact (2px)"},
    {4, "Normal (4px)"},
    {6, "Relaxed (6px)"},
}};

[[nodiscard]] uint64_t fnvMix(uint64_t h, uint64_t v) noexcept {
  return (h ^ v) * 1099511628211ULL;
}

template <typename T, typename ExtractFn>
[[nodiscard]] uint64_t sampleSpanHash(std::span<const T> data,
                                      ExtractFn &&extract) noexcept {
  uint64_t h = fnvMix(14695981039346656037ULL, data.size());
  if (data.empty()) return h;
  constexpr size_t kMaxSamples = 32u;
  const size_t stride =
      data.size() <= kMaxSamples ? 1u : std::max<size_t>(1u, data.size() / kMaxSamples);
  for (size_t i = 0u; i < data.size(); i += stride) {
    h = fnvMix(h, extract(data[i]));
  }
  return fnvMix(h, extract(data.back()));
}

[[nodiscard]] bool matchesNumericText(uint32_t value, std::string_view q) {
  std::array<char, 24> buf{};
  const auto res = std::format_to_n(buf.data(), buf.size() - 1u, "{}", value);
  return MapEditor::Utils::containsInsensitive(
      std::string_view(buf.data(), static_cast<size_t>(res.out - buf.data())), q);
}

[[nodiscard]] bool matchesItemFilter(uint16_t item_id,
                                     const Domain::ItemType *type,
                                     std::string_view q) {
  if (q.empty()) return true;
  if (matchesNumericText(item_id, q)) return true;
  if (!type) return false;
  if (type->client_id > 0u && matchesNumericText(type->client_id, q)) return true;
  return !type->name.empty() && MapEditor::Utils::containsInsensitive(type->name, q);
}

[[nodiscard]] bool matchesBrushFilter(const Brushes::IBrush *brush,
                                      const Domain::ItemDefinitionStore *store,
                                      std::string_view q) {
  if (!brush) return false;
  if (q.empty()) return true;
  if (MapEditor::Utils::containsInsensitive(brush->getName(), q)) return true;
  if (const char *cat = brushCategoryLabel(brush->getType());
      cat && MapEditor::Utils::containsInsensitive(cat, q)) {
    return true;
  }
  const uint16_t pid = brush->getPreviewItemId();
  return pid != 0u && matchesItemFilter(
                          pid, store ? store->getItemTypeByServerId(pid) : nullptr, q);
}

struct SlotVisuals {
  Utils::ResolvedBrushPreview preview{};
  Core::TileIndicatorType indicator = Core::TileIndicatorType::None;
  PaletteDogEarCategory dog_ear = PaletteDogEarCategory::DefaultRaw;
  bool show_decay = false;
};

[[nodiscard]] SlotVisuals resolveSlotVisuals(const ReplaceDialogRenderContext &ctx,
                                             uint16_t item_id,
                                             const Brushes::IBrush *brush,
                                             bool hovered, int64_t anim_ms) {
  SlotVisuals out;
  out.preview.fallbackLabel = "?";
  const bool animate =
      ctx.ui_animation_mode == UiAnimationMode::Always ||
      (ctx.ui_animation_mode == UiAnimationMode::OnHover && hovered);

  if (brush) {
    out.dog_ear = classifyBrushDogEarCategory(brush->getType());
    if (ctx.client_data) {
      out.indicator =
          Utils::resolveBrushIndicator(brush, ctx.client_data, ctx.technical_items);
      if (out.indicator == Core::TileIndicatorType::None) {
        out.preview = Utils::ResolveBrushPreview(
            brush, ctx.client_data, ctx.sprite_manager, animate, anim_ms);
      }
      return out;
    }
    const uint16_t pid = brush->getPreviewItemId();
    out.preview.fallbackLabel =
        brush->getName().empty() ? std::string("?") : brush->getName();
    if (pid != 0u && ctx.item_store && ctx.sprite_manager) {
      if (const Domain::ItemType *t = ctx.item_store->getItemTypeByServerId(pid)) {
        const int f = (animate && t->frames > 1)
                          ? Rendering::ItemAnimation::getPhase(*t, anim_ms, 0, 0, 0)
                          : 0;
        out.preview.texture = Utils::GetItemPreview(*ctx.sprite_manager, t, std::nullopt, f);
        out.preview.isItem = true;
        out.preview.previewId = pid;
      }
    }
    return out;
  }

  out.preview.isItem = true;
  out.preview.previewId = item_id;
  const Domain::ItemType *type =
      ctx.item_store ? ctx.item_store->getItemTypeByServerId(item_id) : nullptr;
  if (!type && ctx.client_data) type = ctx.client_data->getItemTypeByServerId(item_id);
  out.show_decay = ctx.show_decay_markers && type && type->decays();

  if (ctx.brush_registry && item_id != 0u) {
    if (const auto *b = ctx.brush_registry->getBrushForItem(item_id)) {
      out.dog_ear = classifyBrushDogEarCategory(b->getType());
    }
  }
  if (ctx.client_data) {
    out.indicator =
        Utils::resolveItemIndicator(type, ctx.client_data, ctx.technical_items);
  }
  if (out.indicator == Core::TileIndicatorType::None && ctx.sprite_manager && type) {
    const int frame = (animate && type->frames > 1)
                          ? Rendering::ItemAnimation::getPhase(*type, anim_ms, 0, 0, 0)
                          : 0;
    out.preview.texture =
        Utils::GetItemPreview(*ctx.sprite_manager, type, std::nullopt, frame);
  }
  return out;
}

void drawSimilarityScoreChip(ImDrawList *dl, ImVec2 icon_min, ImVec2 icon_max,
                             float score) {
  if (!dl || score < 0.0f) return;
  const int pct = std::clamp(static_cast<int>(std::lround(score * 100.0f)), 0, 100);
  std::array<char, 12> buf{};
  const auto res = std::format_to_n(buf.data(), buf.size() - 1u, "{}%", pct);
  *res.out = '\0';

  Typography::ScopedFont small_font(Typography::Role::Small);
  const ImVec2 tsz = ImGui::CalcTextSize(buf.data(), res.out);
  const float cw = std::ceil(tsz.x + 4.0f);
  const float ch = std::ceil(tsz.y + 1.0f);
  const ImVec2 c_max(std::floor(icon_max.x - 1.0f), std::floor(icon_min.y + 1.0f + ch));
  const ImVec2 c_min(std::max(std::floor(icon_min.x + 1.0f), c_max.x - cw),
                     std::floor(icon_min.y + 1.0f));
  const ImVec4 accent = pct >= 85 ? SC::SAVED : (pct >= 70 ? SC::INFO : SC::WARNING);
  const ImVec4 fg = pct >= 85 ? SC::SuccessText()
                              : (pct >= 70 ? SC::InfoText() : SC::WarningText());
  dl->AddRectFilled(c_min, c_max, ImGui::ColorConvertFloat4ToU32(SC::BadgeBg(accent)), 2.0f);
  dl->AddRect(c_min, c_max,
              ImGui::ColorConvertFloat4ToU32(ImVec4(fg.x, fg.y, fg.z, 0.55f)), 2.0f);
  dl->PushClipRect(c_min, c_max, true);
  dl->AddText(ImVec2(std::floor(c_min.x + 2.0f), std::floor(c_min.y)),
              ImGui::ColorConvertFloat4ToU32(fg), buf.data(), res.out);
  dl->PopClipRect();
}

void renderSimilarityTooltipBand(float score) {
  if (score < 0.0f || !ImGui::BeginTooltip()) return;
  std::array<char, 48> buf{};
  const auto res = std::format_to_n(
      buf.data(), buf.size() - 1u, "Similarity: {:.1f}%",
      std::clamp(static_cast<double>(score) * 100.0, 0.0, 100.0));
  *res.out = '\0';

  Typography::ScopedFont small_bold(Typography::Role::Small, Typography::Weight::Bold);
  const ImVec2 tsz = ImGui::CalcTextSize(buf.data(), res.out);
  const float w = std::max(ImGui::GetContentRegionAvail().x, tsz.x + 14.0f);
  const float h = std::ceil(tsz.y + 8.0f);
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(w, h));
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 p_min(std::floor(pos.x), std::floor(pos.y + 2.0f));
  const ImVec2 p_max(p_min.x + w, p_min.y + h - 2.0f);
  const ImVec4 fg = SC::InfoText();
  dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(SC::BadgeBg(SC::INFO)), 2.0f);
  dl->AddRect(p_min, p_max,
              ImGui::ColorConvertFloat4ToU32(ImVec4(fg.x, fg.y, fg.z, 0.65f)), 2.0f);
  dl->AddText(ImVec2(std::floor(p_min.x + 6.0f),
                     std::floor(p_min.y + (h - 2.0f - tsz.y) * 0.5f)),
              ImGui::ColorConvertFloat4ToU32(fg), buf.data(), res.out);
  ImGui::EndTooltip();
}

void renderFallbackTooltip(const ReplaceDialogRenderContext &ctx,
                           uint16_t item_id, const Brushes::IBrush *brush,
                           float score) {
  if (!ImGui::BeginTooltip()) return;
  if (brush) {
    ImGui::TextUnformatted(brush->getName().data(),
                           brush->getName().data() + brush->getName().size());
    Typography::ScopedFont small_font(Typography::Role::Small);
    const char *cat = brushCategoryLabel(brush->getType());
    const uint16_t pid = brush->getPreviewItemId();
    std::array<char, 96> meta{};
    if (pid != 0u) {
      *std::format_to_n(meta.data(), meta.size() - 1u, "{} | Preview SID: {}",
                        cat ? cat : "Brush", pid).out = '\0';
    } else {
      *std::format_to_n(meta.data(), meta.size() - 1u, "{}", cat ? cat : "Brush").out = '\0';
    }
    ImGui::TextColored(SC::MutedText(), "%s", meta.data());
  } else {
    const Domain::ItemType *type =
        ctx.item_store ? ctx.item_store->getItemTypeByServerId(item_id) : nullptr;
    const std::string title = formatRawBrushTitle(item_id, type);
    ImGui::TextUnformatted(title.data(), title.data() + title.size());
    Typography::ScopedFont small_font(Typography::Role::Small);
    std::array<char, 96> meta{};
    if (type) {
      *std::format_to_n(meta.data(), meta.size() - 1u, "SID: {} | CID: {}",
                        item_id, type->client_id).out = '\0';
    } else {
      *std::format_to_n(meta.data(), meta.size() - 1u, "SID: {}", item_id).out = '\0';
    }
    ImGui::TextColored(SC::MutedText(), "%s", meta.data());
    if (score >= 0.0f) {
      std::array<char, 48> sbuf{};
      *std::format_to_n(sbuf.data(), sbuf.size() - 1u, "Similarity: {:.1f}%",
                        std::clamp(static_cast<double>(score) * 100.0, 0.0, 100.0)).out = '\0';
      ImGui::TextColored(SC::InfoText(), "%s", sbuf.data());
    }
  }
  ImGui::EndTooltip();
}

} // namespace

bool renderReplaceGridToolbar(const char *id_prefix,
                              ReplaceGridToolbarState &state,
                              bool show_score_toggle,
                              bool *view_prefs_changed_out) {
  bool changed = false;
  bool prefs_changed = false;
  const float btn_sz = ImGui::GetFrameHeight();
  constexpr float kGap = 2.0f;

  ImGui::PushID(id_prefix ? id_prefix : "grid_toolbar");

  auto renderSortMenu = [&](Services::PaletteSortDirection dir) {
    constexpr std::array<std::pair<const char *, Services::PaletteSortKey>, 3> kItems{{
        {"Default", Services::PaletteSortKey::Default},
        {"By ID", Services::PaletteSortKey::ById},
        {"By Name", Services::PaletteSortKey::ByName},
    }};
    for (const auto &[label, key] : kItems) {
      const bool checked = (key == Services::PaletteSortKey::Default)
                               ? (state.sort_key == Services::PaletteSortKey::Default)
                               : (state.sort_key == key && state.sort_dir == dir);
      if (ImGui::MenuItem(label, nullptr, checked)) {
        state.sort_key = key;
        if (key != Services::PaletteSortKey::Default) state.sort_dir = dir;
        changed = true;
      }
    }
  };

  const bool has_sort = (state.sort_key != Services::PaletteSortKey::Default);
  Utils::RenderSquareMenuButton(
      "sort_asc", ICON_FA_ARROW_DOWN_A_Z, "Sort ascending (A-Z)", "##SortAscPopup",
      [&]() { renderSortMenu(Services::PaletteSortDirection::Ascending); },
      has_sort && state.sort_dir == Services::PaletteSortDirection::Ascending,
      false, SC::INFO, btn_sz);
  ImGui::SameLine(0.0f, kGap);
  Utils::RenderSquareMenuButton(
      "sort_desc", ICON_FA_ARROW_DOWN_Z_A, "Sort descending (Z-A)", "##SortDescPopup",
      [&]() { renderSortMenu(Services::PaletteSortDirection::Descending); },
      has_sort && state.sort_dir == Services::PaletteSortDirection::Descending,
      false, SC::INFO, btn_sz);
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton("toggle_labels", ICON_FA_TAG, "Toggle item labels",
                                    state.show_labels, false, SC::INFO, btn_sz)) {
    state.show_labels = !state.show_labels;
    changed = prefs_changed = true;
  }
  ImGui::SameLine(0.0f, kGap);
  Utils::RenderSquareMenuButton(
      "tile_size", ICON_FA_MAXIMIZE, "Tile size", "##TileSizePopup",
      [&]() {
        const int cur = normalizeReplaceTileSize(state.tile_size);
        for (const int sz : kTileSizePresets) {
          std::array<char, 24> buf{};
          *std::format_to_n(buf.data(), buf.size() - 1u, "{}x{}", sz, sz).out = '\0';
          if (ImGui::MenuItem(buf.data(), nullptr, cur == sz)) {
            state.tile_size = sz;
            changed = prefs_changed = true;
          }
        }
      },
      false, false, SC::INFO, btn_sz);
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton("brush_indicator", ICON_FA_PAINTBRUSH,
                                    "Toggle brush indicator (dog-ear)",
                                    state.show_brush_indicator, false, SC::INFO, btn_sz)) {
    state.show_brush_indicator = !state.show_brush_indicator;
    changed = prefs_changed = true;
  }
  ImGui::SameLine(0.0f, kGap);
  Utils::RenderSquareMenuButton(
      "grid_spacing", ICON_FA_TABLE_CELLS, "Grid spacing", "##GridSpacingPopup",
      [&]() {
        const int cur = Services::normalizePaletteGridSpacing(state.grid_spacing);
        for (const auto &[px, label] : kSpacingPresets) {
          if (ImGui::MenuItem(label, nullptr, cur == px)) {
            state.grid_spacing = px;
            changed = prefs_changed = true;
          }
        }
      },
      false, false, SC::INFO, btn_sz);
  if (show_score_toggle) {
    ImGui::SameLine(0.0f, kGap);
    if (Utils::RenderSquareIconButton("score_chips", ICON_FA_PERCENT,
                                      "Toggle similarity percentage chips on tiles",
                                      state.show_similarity_scores, false, SC::INFO, btn_sz)) {
      state.show_similarity_scores = !state.show_similarity_scores;
      changed = prefs_changed = true;
    }
  }

  const bool has_filter = (state.filter_buf[0] != '\0');
  ImGui::SetNextItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x - btn_sz - kGap));
  if (ImGui::InputTextWithHint("##FilterInput", "Search name, SID, CID...",
                               state.filter_buf.data(), state.filter_buf.size())) {
    changed = true;
  }
  if (ImGui::IsItemActive() && has_filter && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    state.clearFilter();
    changed = true;
  }
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton("clear_filter", ICON_FA_XMARK, "Clear search filter",
                                    false, !has_filter, SC::INFO, btn_sz)) {
    state.clearFilter();
    changed = true;
  }
  ImGui::PopID();

  if (prefs_changed && view_prefs_changed_out) *view_prefs_changed_out = true;
  return changed;
}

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
  selected_flags_.clear();
  selection_anchor_ = -1;
  tooltip_card_.reset();
}

void ReplaceItemGridWidget::sortFilteredEntries(
    const ReplaceDialogRenderContext &ctx,
    const ReplaceGridToolbarState &toolbar, bool is_brush_mode) {
  (void)ctx;
  if (toolbar.sort_key == Services::PaletteSortKey::Default) return;
  const bool asc = (toolbar.sort_dir == Services::PaletteSortDirection::Ascending);
  std::stable_sort(entries_.begin(), entries_.end(),
                   [&](const FilteredEntry &a, const FilteredEntry &b) {
                     int cmp = 0;
                     if (toolbar.sort_key == Services::PaletteSortKey::ById) {
                       const uint32_t ia =
                           is_brush_mode && a.brush ? a.brush->getPreviewItemId() : a.item_id;
                       const uint32_t ib =
                           is_brush_mode && b.brush ? b.brush->getPreviewItemId() : b.item_id;
                       cmp = (ia < ib) ? -1 : (ia > ib ? 1 : 0);
                     } else {
                       cmp = MapEditor::Utils::compareIgnoreCaseAscii(a.label, b.label);
                       if (cmp == 0 && !is_brush_mode) {
                         cmp = (a.item_id < b.item_id) ? -1 : (a.item_id > b.item_id ? 1 : 0);
                       }
                     }
                     return asc ? (cmp < 0) : (cmp > 0);
                   });
}

void ReplaceItemGridWidget::syncItemEntries(const ReplaceDialogRenderContext &ctx,
                                            const ReplaceGridToolbarState &toolbar,
                                            std::span<const uint16_t> item_ids) {
  const std::string_view q = MapEditor::Utils::trimAsciiWhitespace(toolbar.filterText());
  const uint64_t hash = sampleSpanHash(item_ids, [](uint16_t id) noexcept { return uint64_t{id}; });
  if (cache_valid_ && fingerprint_.matches(1u, item_ids.data(), item_ids.size(), hash,
                                           ctx.catalog_epoch, ctx.brush_epoch, toolbar.sort_key,
                                           toolbar.sort_dir, q)) {
    return;
  }
  fingerprint_ = {1u, item_ids.data(), item_ids.size(), hash, ctx.catalog_epoch, ctx.brush_epoch,
                  toolbar.sort_key, toolbar.sort_dir, std::string(q)};
  cache_valid_ = true;
  entries_.clear();
  entries_.reserve(item_ids.size());
  for (const uint16_t id : item_ids) {
    if (id < 100u) continue;
    const Domain::ItemType *t = ctx.item_store ? ctx.item_store->getItemTypeByServerId(id) : nullptr;
    if (matchesItemFilter(id, t, q)) {
      entries_.push_back({id, nullptr, -1.0f, false, formatRawDisplayName(id, t)});
    }
  }
  sortFilteredEntries(ctx, toolbar, false);
  selected_flags_.assign(entries_.size(), 0u);
  selection_anchor_ = -1;
  tooltip_card_.onListRebuilt();
}

void ReplaceItemGridWidget::syncMatchEntries(
    const ReplaceDialogRenderContext &ctx, const ReplaceGridToolbarState &toolbar,
    std::span<const Domain::Replace::SimilarItemMatch> matches) {
  const std::string_view q = MapEditor::Utils::trimAsciiWhitespace(toolbar.filterText());
  const uint64_t hash = sampleSpanHash(
      matches, [](const Domain::Replace::SimilarItemMatch &m) noexcept {
        const auto s = static_cast<uint32_t>(std::clamp(std::lround(m.score * 10000.0f), 0L, 10000L));
        return (uint64_t{m.item_id} << 16u) | uint64_t{s};
      });
  if (cache_valid_ && fingerprint_.matches(2u, matches.data(), matches.size(), hash,
                                           ctx.catalog_epoch, ctx.brush_epoch, toolbar.sort_key,
                                           toolbar.sort_dir, q)) {
    return;
  }
  fingerprint_ = {2u, matches.data(), matches.size(), hash, ctx.catalog_epoch, ctx.brush_epoch,
                  toolbar.sort_key, toolbar.sort_dir, std::string(q)};
  cache_valid_ = true;
  entries_.clear();
  entries_.reserve(matches.size());
  for (const auto &m : matches) {
    if (m.item_id < 100u) continue;
    const Domain::ItemType *t = ctx.item_store ? ctx.item_store->getItemTypeByServerId(m.item_id) : nullptr;
    if (matchesItemFilter(m.item_id, t, q)) {
      entries_.push_back({m.item_id, nullptr, m.score, true, formatRawDisplayName(m.item_id, t)});
    }
  }
  sortFilteredEntries(ctx, toolbar, false);
  selected_flags_.assign(entries_.size(), 0u);
  selection_anchor_ = -1;
  tooltip_card_.onListRebuilt();
}

void ReplaceItemGridWidget::syncBrushEntries(const ReplaceDialogRenderContext &ctx,
                                             const ReplaceGridToolbarState &toolbar,
                                             std::span<const Brushes::IBrush *const> brushes) {
  const std::string_view q = MapEditor::Utils::trimAsciiWhitespace(toolbar.filterText());
  const uint64_t hash = sampleSpanHash(brushes, [](const Brushes::IBrush *b) noexcept {
    return reinterpret_cast<uintptr_t>(b);
  });
  if (cache_valid_ && fingerprint_.matches(3u, brushes.data(), brushes.size(), hash,
                                           ctx.catalog_epoch, ctx.brush_epoch, toolbar.sort_key,
                                           toolbar.sort_dir, q)) {
    return;
  }
  fingerprint_ = {3u, brushes.data(), brushes.size(), hash, ctx.catalog_epoch, ctx.brush_epoch,
                  toolbar.sort_key, toolbar.sort_dir, std::string(q)};
  cache_valid_ = true;
  entries_.clear();
  entries_.reserve(brushes.size());
  for (const Brushes::IBrush *b : brushes) {
    if (matchesBrushFilter(b, ctx.item_store, q)) {
      entries_.push_back({b->getPreviewItemId(), b, -1.0f, false, b->getName()});
    }
  }
  sortFilteredEntries(ctx, toolbar, true);
  selected_flags_.clear();
  selection_anchor_ = -1;
  tooltip_card_.onListRebuilt();
}

void ReplaceItemGridWidget::handleItemSelectionClick(int index) {
  if (index < 0 || static_cast<size_t>(index) >= selected_flags_.size()) return;
  const ImGuiIO &io = ImGui::GetIO();
  if (io.KeyShift && selection_anchor_ >= 0 &&
      static_cast<size_t>(selection_anchor_) < selected_flags_.size()) {
    if (!io.KeyCtrl) std::fill(selected_flags_.begin(), selected_flags_.end(), uint8_t{0u});
    for (int i = std::min(selection_anchor_, index); i <= std::max(selection_anchor_, index); ++i) {
      selected_flags_[static_cast<size_t>(i)] = 1u;
    }
  } else if (io.KeyCtrl) {
    selected_flags_[static_cast<size_t>(index)] ^= 1u;
    selection_anchor_ = index;
  } else {
    std::fill(selected_flags_.begin(), selected_flags_.end(), uint8_t{0u});
    selected_flags_[static_cast<size_t>(index)] = 1u;
    selection_anchor_ = index;
  }
}

void ReplaceItemGridWidget::renderHoverTooltip(const ReplaceDialogRenderContext &ctx,
                                               const PaletteSlotColors &slot_colors,
                                               const FilteredEntry *hovered_entry,
                                               bool wheel_scrolled, int64_t anim_elapsed_ms) {
  const double now_sec = ImGui::GetTime();
  if (!ctx.tooltips_enabled || !hovered_entry || wheel_scrolled ||
      ImGui::GetDragDropPayload() != nullptr) {
    static_cast<void>(tooltip_card_.updateHoverTarget(nullptr, 0u, now_sec, ctx.tooltip_delay_ms));
    return;
  }
  const Brushes::IBrush *brush = hovered_entry->brush;
  const uint16_t raw_id = brush ? uint16_t{0u} : hovered_entry->item_id;
  if (!tooltip_card_.updateHoverTarget(brush, raw_id, now_sec, ctx.tooltip_delay_ms)) return;

  if (ctx.client_data) {
    tooltip_card_.renderTooltip({
        .brush = brush, .rawItemId = raw_id, .brushRegistry = ctx.brush_registry,
        .clientData = ctx.client_data, .technicalItems = ctx.technical_items,
        .spriteManager = ctx.sprite_manager, .uiAnimationMode = ctx.ui_animation_mode,
        .tileSize = ctx.tooltip_tile_size, .elapsedMs = anim_elapsed_ms,
        .nowSeconds = now_sec, .isLightTheme = slot_colors.isLightTheme,
    });
    if (hovered_entry->has_score) renderSimilarityTooltipBand(hovered_entry->score);
  } else {
    renderFallbackTooltip(ctx, hovered_entry->item_id, brush,
                          hovered_entry->has_score ? hovered_entry->score : -1.0f);
  }
}

void ReplaceItemGridWidget::renderEntriesGrid(
    const char *child_id, const ReplaceDialogRenderContext &ctx,
    const ReplaceGridToolbarState &toolbar, bool is_brush_mode,
    bool show_score_chips, bool allow_drag, std::string_view empty_message,
    uint16_t *clicked_item_out, const Brushes::IBrush **selected_brush_in_out) {
  const int spacing = Services::normalizePaletteGridSpacing(toolbar.grid_spacing);
  const float icon_sz = static_cast<float>(normalizeReplaceTileSize(toolbar.tile_size));
  const float cell_w = paletteGridCellWidth(icon_sz);
  const float cell_h = paletteGridCellHeight(icon_sz, toolbar.show_labels);
  const float stride = cell_h + static_cast<float>(spacing);
  const PaletteSlotColors slot_colors = resolvePaletteSlotColors();
  const int64_t anim_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now().time_since_epoch()).count();
  const FilteredEntry *hovered_entry = nullptr;
  bool wheel_scrolled = false;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, static_cast<float>(spacing)));
  if (ImGui::BeginChild(child_id, ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
    const ImGuiIO &io = ImGui::GetIO();
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
        (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f)) {
      tooltip_card_.onWheel();
      wheel_scrolled = true;
    }
    if (entries_.empty()) {
      ImGui::Spacing();
      ImGui::Indent(10.0f);
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::PushTextWrapPos(std::max(120.0f, ImGui::GetContentRegionAvail().x - 10.0f));
      ImGui::TextColored(SC::MutedText(), "%.*s", static_cast<int>(empty_message.size()),
                         empty_message.data());
      ImGui::PopTextWrapPos();
      ImGui::Unindent(10.0f);
    } else {
      const int total = static_cast<int>(entries_.size());
      const int avail_w = std::max(1, static_cast<int>(std::floor(ImGui::GetContentRegionAvail().x)));
      const JustifiedGridLayout layout =
          computeJustifiedGridColumns(avail_w, static_cast<int>(std::lround(cell_w)), spacing);
      const int cols = layout.columns;
      const float start_x = ImGui::GetCursorPosX();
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
            const FilteredEntry &entry = entries_[static_cast<size_t>(i)];
            ImGui::SetCursorPos(ImVec2(
                start_x + static_cast<float>(justifiedColumnX(layout, i - r_start)), row_y));
            ImGui::PushID(i);
            const ImVec2 c_min = ImGui::GetCursorScreenPos();
            const ImVec2 c_max(c_min.x + cell_w, c_min.y + cell_h);

            ImGui::InvisibleButton("##grid_slot", ImVec2(cell_w, cell_h));
            const bool hovered = ImGui::IsItemHovered();
            if (hovered) hovered_entry = &entry;

            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
              if (is_brush_mode) {
                if (selected_brush_in_out) *selected_brush_in_out = entry.brush;
                tooltip_card_.onClick(entry.brush);
              } else {
                handleItemSelectionClick(i);
                tooltip_card_.onClickItem(entry.item_id);
                if (clicked_item_out) *clicked_item_out = entry.item_id;
              }
            }

            if (!is_brush_mode && allow_drag &&
                ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
              if (static_cast<size_t>(i) < selected_flags_.size() &&
                  selected_flags_[static_cast<size_t>(i)] == 0u) {
                std::fill(selected_flags_.begin(), selected_flags_.end(), uint8_t{0u});
                selected_flags_[static_cast<size_t>(i)] = 1u;
                selection_anchor_ = i;
              }
              drag_ids_scratch_.clear();
              for (size_t k = 0u; k < entries_.size() && k < selected_flags_.size(); ++k) {
                if (selected_flags_[k] != 0u && entries_[k].item_id != 0u) {
                  drag_ids_scratch_.push_back(entries_[k].item_id);
                  if (drag_ids_scratch_.size() >= kMaxReplaceDragItems) break;
                }
              }
              if (drag_ids_scratch_.empty() && entry.item_id != 0u) {
                drag_ids_scratch_.push_back(entry.item_id);
              }
              const ReplaceItemDragPayload payload = makeReplaceItemDragPayload(drag_ids_scratch_);
              ImGui::SetDragDropPayload(kReplaceItemDragPayloadType, &payload, sizeof(payload));
              if (drag_ids_scratch_.size() == 1u) {
                ImGui::TextUnformatted(entry.label.data(), entry.label.data() + entry.label.size());
              } else {
                std::array<char, 64> drag_lbl{};
                *std::format_to_n(drag_lbl.data(), drag_lbl.size() - 1u, "Dragging {} items",
                                  drag_ids_scratch_.size()).out = '\0';
                ImGui::TextUnformatted(drag_lbl.data());
              }
              ImGui::EndDragDropSource();
            }

            const bool selected =
                is_brush_mode ? (selected_brush_in_out && *selected_brush_in_out == entry.brush)
                              : (static_cast<size_t>(i) < selected_flags_.size() &&
                                 selected_flags_[static_cast<size_t>(i)] != 0u);
            const SlotVisuals vis =
                resolveSlotVisuals(ctx, entry.item_id, is_brush_mode ? entry.brush : nullptr,
                                   hovered, anim_ms);
            renderGridSlot(dl, {.cellMin = c_min, .cellMax = c_max, .iconSize = icon_sz,
                                .preview = &vis.preview, .label = entry.label,
                                .dogEarCategory = vis.dog_ear, .indicator = vis.indicator,
                                .showLabels = toolbar.show_labels,
                                .showDogEar = toolbar.show_brush_indicator,
                                .showDecayBadge = vis.show_decay, .selected = selected,
                                .hovered = hovered},
                           slot_colors);
            if (!is_brush_mode && show_score_chips && entry.has_score) {
              const float ix0 = std::floor(c_min.x + ((c_max.x - c_min.x) - icon_sz) * 0.5f);
              const float iy0 = std::floor(c_min.y) + kPaletteSlotIconInset;
              drawSimilarityScoreChip(dl, ImVec2(ix0, iy0), ImVec2(ix0 + icon_sz, iy0 + icon_sz),
                                      entry.score);
            }
            ImGui::PopID();
          }
        }
      }
      ImGui::PopStyleVar();
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();
  renderHoverTooltip(ctx, slot_colors, hovered_entry, wheel_scrolled, anim_ms);
}

void ReplaceItemGridWidget::renderItems(const char *child_id, const ReplaceDialogRenderContext &ctx,
                                        const ReplaceGridToolbarState &toolbar,
                                        std::span<const uint16_t> item_ids, bool allow_drag,
                                        std::string_view empty_message, uint16_t *clicked_item_out) {
  syncItemEntries(ctx, toolbar, item_ids);
  renderEntriesGrid(child_id, ctx, toolbar, false, false, allow_drag, empty_message,
                    clicked_item_out, nullptr);
}

void ReplaceItemGridWidget::renderMatches(
    const char *child_id, const ReplaceDialogRenderContext &ctx,
    const ReplaceGridToolbarState &toolbar,
    std::span<const Domain::Replace::SimilarItemMatch> matches, bool show_score_chips,
    bool allow_drag, std::string_view empty_message, uint16_t *clicked_item_out) {
  syncMatchEntries(ctx, toolbar, matches);
  renderEntriesGrid(child_id, ctx, toolbar, false, show_score_chips, allow_drag, empty_message,
                    clicked_item_out, nullptr);
}

void ReplaceItemGridWidget::renderBrushes(const char *child_id,
                                          const ReplaceDialogRenderContext &ctx,
                                          const ReplaceGridToolbarState &toolbar,
                                          std::span<const Brushes::IBrush *const> brushes,
                                          std::string_view empty_message,
                                          const Brushes::IBrush **selected_brush_in_out) {
  syncBrushEntries(ctx, toolbar, brushes);
  renderEntriesGrid(child_id, ctx, toolbar, true, false, false, empty_message, nullptr,
                    selected_brush_in_out);
}

} // namespace MapEditor::UI::Dialogs
