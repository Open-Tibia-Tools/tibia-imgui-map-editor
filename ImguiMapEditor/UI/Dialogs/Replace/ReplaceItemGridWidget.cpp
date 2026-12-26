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
#include "Utils/AsciiStringUtils.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <imgui.h>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;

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

[[nodiscard]] Rendering::Texture *
resolveAnimatedItemTexture(Services::SpriteManager *sprites,
                           const Domain::ItemType *type, bool animate,
                           int64_t anim_ms) {
  if (!sprites || !type) return nullptr;
  const int frame =
      (animate && type->frames > 1)
          ? Rendering::ItemAnimation::getPhase(*type, anim_ms, 0, 0, 0)
          : 0;
  return Utils::GetItemPreview(*sprites, type, std::nullopt, frame);
}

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
    if (const Domain::ItemType *t =
            (pid != 0u && ctx.item_store) ? ctx.item_store->getItemTypeByServerId(pid) : nullptr) {
      out.preview.texture = resolveAnimatedItemTexture(ctx.sprite_manager, t, animate, anim_ms);
      out.preview.isItem = true;
      out.preview.previewId = pid;
    }
    return out;
  }

  out.preview.isItem = true;
  out.preview.previewId = item_id;
  const Domain::ItemType *type =
      ctx.item_store ? ctx.item_store->getItemTypeByServerId(item_id) : nullptr;
  if (!type && ctx.client_data) type = ctx.client_data->getItemTypeByServerId(item_id);
  out.show_decay = ctx.show_decay_markers && type && type->decays();
  if (const auto *b = (ctx.brush_registry && item_id != 0u)
                          ? ctx.brush_registry->getBrushForItem(item_id)
                          : nullptr) {
    out.dog_ear = classifyBrushDogEarCategory(b->getType());
  }
  if (ctx.client_data) {
    out.indicator = Utils::resolveItemIndicator(type, ctx.client_data, ctx.technical_items);
  }
  if (out.indicator == Core::TileIndicatorType::None) {
    out.preview.texture = resolveAnimatedItemTexture(ctx.sprite_manager, type, animate, anim_ms);
  }
  return out;
}

constexpr float kScoreStripTopGap = 2.0f;
constexpr float kScorePillPadX = 4.0f;
constexpr float kScorePillPadY = 2.0f;

struct ScoreTierStyle {
  ImVec4 bg{};
  ImVec4 border{};
  ImVec4 fg{};
};

[[nodiscard]] ScoreTierStyle resolveScoreTierStyle(int pct) {
  if (pct >= 85) {
    const ImVec4 fg = SC::SuccessText();
    return {SC::BadgeBg(SC::SAVED), ImVec4(fg.x, fg.y, fg.z, 0.55f), fg};
  }
  if (pct >= 70) {
    const ImVec4 fg = SC::InfoText();
    return {SC::BadgeBg(SC::INFO), ImVec4(fg.x, fg.y, fg.z, 0.55f), fg};
  }
  if (pct >= 50) {
    const ImVec4 fg = SC::WarningText();
    return {SC::BadgeBg(SC::WARNING), ImVec4(fg.x, fg.y, fg.z, 0.55f), fg};
  }
  return {SC::FieldTint(SC::MUTED, 0.10f),
          ImGui::GetStyleColorVec4(ImGuiCol_Border), SC::TextDim()};
}

[[nodiscard]] float similarityScoreStripHeight() {
  if (ImGui::GetCurrentContext() == nullptr) return 21.0f;
  Typography::ScopedFont small_font(Typography::Role::Small);
  return kScoreStripTopGap +
         std::ceil(ImGui::GetTextLineHeight() + 2.0f * kScorePillPadY);
}

void drawSimilarityScoreCaption(ImDrawList *dl, ImVec2 strip_min,
                                ImVec2 strip_max, float score) {
  if (!dl || score < 0.0f) return;
  const int pct =
      std::clamp(static_cast<int>(std::lround(score * 100.0f)), 0, 100);
  std::array<char, 12> buf{};
  const auto res = std::format_to_n(buf.data(), buf.size() - 1u, "{}%", pct);
  *res.out = '\0';

  Typography::ScopedFont small_font(Typography::Role::Small);
  const float strip_w = std::max(1.0f, strip_max.x - strip_min.x);
  const float pill_h =
      std::max(1.0f, (strip_max.y - strip_min.y) - kScoreStripTopGap);
  const ImVec2 tsz = ImGui::CalcTextSize(buf.data(), res.out);
  const float pill_w =
      std::min(strip_w, std::ceil(tsz.x + 2.0f * kScorePillPadX));
  const float px0 = std::floor(strip_min.x + (strip_w - pill_w) * 0.5f);
  const float py0 = std::floor(strip_min.y + kScoreStripTopGap);
  const ImVec2 p_min(px0, py0);
  const ImVec2 p_max(px0 + pill_w, py0 + pill_h);

  const ScoreTierStyle tier = resolveScoreTierStyle(pct);
  dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(tier.bg), 2.0f);
  dl->AddRect(p_min, p_max, ImGui::ColorConvertFloat4ToU32(tier.border), 2.0f);
  dl->PushClipRect(p_min, p_max, true);
  dl->AddText(ImVec2(std::floor(p_min.x + (pill_w - tsz.x) * 0.5f),
                     std::floor(p_min.y + (pill_h - tsz.y) * 0.5f)),
              ImGui::ColorConvertFloat4ToU32(tier.fg), buf.data(), res.out);
  dl->PopClipRect();
}

[[nodiscard]] float calcTextW(std::string_view sv) {
  return sv.empty() ? 0.0f : ImGui::CalcTextSize(sv.data(), sv.data() + sv.size()).x;
}

[[nodiscard]] size_t nextUtf8Boundary(std::string_view s, size_t i) noexcept {
  size_t next = i + 1u;
  while (next < s.size() && (static_cast<unsigned char>(s[next]) & 0xC0u) == 0x80u) {
    ++next;
  }
  return next;
}

[[nodiscard]] size_t fitUtf8Prefix(std::string_view s, float max_w) {
  size_t best = 0u;
  for (size_t i = 0u; i < s.size();) {
    const size_t next = nextUtf8Boundary(s, i);
    if (calcTextW(s.substr(0u, next)) > max_w) break;
    best = next;
    i = next;
  }
  return best;
}

[[nodiscard]] std::string_view ellipsizeLine(std::string_view s, float max_w,
                                             char *buf, size_t cap) {
  if (s.empty() || calcTextW(s) <= max_w) return s;
  constexpr std::string_view kDots = "...";
  const float dots_w = calcTextW(kDots);
  if (max_w <= dots_w || cap <= kDots.size() + 1u) return kDots;
  size_t keep = std::min(fitUtf8Prefix(s, max_w - dots_w), cap - kDots.size() - 1u);
  while (keep > 0u && keep < s.size() &&
         (static_cast<unsigned char>(s[keep]) & 0xC0u) == 0x80u) {
    --keep;
  }
  if (keep > 0u) std::memcpy(buf, s.data(), keep);
  std::memcpy(buf + keep, kDots.data(), kDots.size());
  buf[keep + kDots.size()] = '\0';
  return {buf, keep + kDots.size()};
}

void drawCaptionItemLabel(ImDrawList *dl, float x0, float x1, float y0,
                          float y1, std::string_view label,
                          const PaletteSlotColors &colors) {
  if (!dl || label.empty() || y1 <= y0 + 4.0f) return;
  Typography::ScopedFont small_font(Typography::Role::Small);
  const float max_w = std::max(8.0f, (x1 - x0) - 4.0f);
  const float line_h = ImGui::GetTextLineHeight();
  const float cx = (x0 + x1) * 0.5f;

  std::string_view l1 = label, l2{};
  if (calcTextW(label) > max_w) {
    if (const size_t d = label.find(" - ");
        d != std::string_view::npos && d > 0u && calcTextW(label.substr(0u, d)) <= max_w) {
      l1 = label.substr(0u, d);
      l2 = label.substr(d + 3u);
    } else {
      size_t split = std::string_view::npos;
      for (size_t i = 1u; i < label.size(); ++i) {
        if (label[i] != ' ' && label[i] != '-') continue;
        if (calcTextW(label.substr(0u, label[i] == '-' ? i + 1u : i)) <= max_w) split = i;
        else break;
      }
      if (split != std::string_view::npos) {
        l1 = label.substr(0u, label[split] == '-' ? split + 1u : split);
        l2 = label.substr(split + 1u);
      } else {
        const size_t cut = std::max(fitUtf8Prefix(label, max_w), nextUtf8Boundary(label, 0u));
        l1 = label.substr(0u, cut);
        l2 = label.substr(cut);
      }
    }
    auto isSep = [](char c) { return c == ' ' || c == '-' || c == '\t'; };
    while (!l1.empty() && isSep(l1.back())) l1.remove_suffix(1u);
    while (!l2.empty() && isSep(l2.front())) l2.remove_prefix(1u);
    while (!l2.empty() && isSep(l2.back())) l2.remove_suffix(1u);
  }

  std::array<char, 128> b1{}, b2{};
  l1 = ellipsizeLine(l1, max_w, b1.data(), b1.size());
  if (!l2.empty()) l2 = ellipsizeLine(l2, max_w, b2.data(), b2.size());

  dl->PushClipRect(ImVec2(x0 + 2.0f, y0 + 1.0f), ImVec2(x1 - 2.0f, y1 - 1.0f), true);
  auto drawLine = [&](std::string_view sv, float y) {
    if (!sv.empty()) {
      dl->AddText(ImVec2(std::floor(cx - calcTextW(sv) * 0.5f), std::floor(y)),
                  colors.textPrimary, sv.data(), sv.data() + sv.size());
    }
  };
  if (l2.empty()) {
    drawLine(l1, y0 + ((y1 - y0) - line_h) * 0.5f);
  } else {
    const float sy = y0 + std::max(1.0f, ((y1 - y0) - (line_h * 2.0f + 1.0f)) * 0.5f);
    drawLine(l1, sy);
    drawLine(l2, sy + line_h + 1.0f);
  }
  dl->PopClipRect();
}

void renderSimilarityTooltipBand(float score) {
  if (score < 0.0f || !ImGui::BeginTooltip()) return;
  {
    const double clamped = std::clamp(static_cast<double>(score) * 100.0, 0.0, 100.0);
    const int pct = std::clamp(static_cast<int>(std::lround(clamped)), 0, 100);
    std::array<char, 48> buf{};
    const auto res =
        std::format_to_n(buf.data(), buf.size() - 1u, "Similarity: {:.1f}%", clamped);
    *res.out = '\0';

    Typography::ScopedFont small_bold(Typography::Role::Small, Typography::Weight::Bold);
    const ImVec2 tsz = ImGui::CalcTextSize(buf.data(), res.out);
    const float min_w = std::ceil(tsz.x + 14.0f);
    const float draw_w = std::ceil(std::max(ImGui::GetContentRegionAvail().x, min_w));
    const float h = std::ceil(tsz.y + 6.0f);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    // Reserve min_w (not draw_w) so AlwaysAutoResize can shrink when switching
    // from a wider tooltip card to a narrower one.
    ImGui::Dummy(ImVec2(min_w, h));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 p_min(std::floor(pos.x), std::floor(pos.y));
    const ImVec2 p_max(p_min.x + draw_w, p_min.y + h);
    const ScoreTierStyle tier = resolveScoreTierStyle(pct);
    dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(tier.bg), 2.0f);
    dl->AddRect(p_min, p_max, ImGui::ColorConvertFloat4ToU32(tier.border), 2.0f);
    dl->AddText(ImVec2(std::floor(p_min.x + 6.0f),
                       std::floor(p_min.y + (h - tsz.y) * 0.5f)),
                ImGui::ColorConvertFloat4ToU32(tier.fg), buf.data(), res.out);
  }
  ImGui::EndTooltip();
}

void renderFallbackTooltip(const ReplaceDialogRenderContext &ctx,
                           uint16_t item_id, const Brushes::IBrush *brush,
                           float score) {
  if (!ImGui::BeginTooltip()) return;
  {
    std::array<char, 96> meta{};
    if (brush) {
      ImGui::TextUnformatted(brush->getName().data(),
                             brush->getName().data() + brush->getName().size());
      const char *cat = brushCategoryLabel(brush->getType());
      if (const uint16_t pid = brush->getPreviewItemId(); pid != 0u) {
        *std::format_to_n(meta.data(), meta.size() - 1u, "{} | Preview SID: {}",
                          cat ? cat : "Brush", pid).out = '\0';
      } else {
        *std::format_to_n(meta.data(), meta.size() - 1u, "{}", cat ? cat : "Brush").out = '\0';
      }
    } else {
      const Domain::ItemType *type =
          ctx.item_store ? ctx.item_store->getItemTypeByServerId(item_id) : nullptr;
      const std::string title = formatRawBrushTitle(item_id, type);
      ImGui::TextUnformatted(title.data(), title.data() + title.size());
      if (type) {
        *std::format_to_n(meta.data(), meta.size() - 1u, "SID: {} | CID: {}",
                          item_id, type->client_id).out = '\0';
      } else {
        *std::format_to_n(meta.data(), meta.size() - 1u, "SID: {}", item_id).out = '\0';
      }
    }

    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextColored(SC::MutedText(), "%s", meta.data());
    if (!brush && score >= 0.0f) {
      const double clamped = std::clamp(static_cast<double>(score) * 100.0, 0.0, 100.0);
      const int pct = std::clamp(static_cast<int>(std::lround(clamped)), 0, 100);
      std::array<char, 48> sbuf{};
      *std::format_to_n(sbuf.data(), sbuf.size() - 1u, "Similarity: {:.1f}%", clamped).out = '\0';
      ImGui::TextColored(resolveScoreTierStyle(pct).fg, "%s", sbuf.data());
    }
  }
  ImGui::EndTooltip();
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
  selected_flags_.clear();
  selection_anchor_ = -1;
  tooltip_card_.reset();
}

void ReplaceItemGridWidget::finalizeSyncedEntries(
    const ReplaceGridToolbarState &toolbar, bool is_brush_mode) {
  if (toolbar.sort_key != Services::PaletteSortKey::Default) {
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
  if (is_brush_mode) selected_flags_.clear();
  else selected_flags_.assign(entries_.size(), 0u);
  selection_anchor_ = -1;
  tooltip_card_.onListRebuilt();
}

bool ReplaceItemGridWidget::prepareSyncCache(
    uint8_t mode, const void *data_ptr, size_t source_size,
    uint64_t sample_hash, const ReplaceDialogRenderContext &ctx,
    const ReplaceGridToolbarState &toolbar, std::string_view query) {
  if (cache_valid_ &&
      fingerprint_.matches(mode, data_ptr, source_size, sample_hash,
                           ctx.catalog_epoch, ctx.brush_epoch, toolbar.sort_key,
                           toolbar.sort_dir, query)) {
    return false;
  }
  fingerprint_ = {mode, data_ptr, source_size, sample_hash, ctx.catalog_epoch,
                  ctx.brush_epoch, toolbar.sort_key, toolbar.sort_dir,
                  std::string(query)};
  cache_valid_ = true;
  entries_.clear();
  entries_.reserve(source_size);
  return true;
}

void ReplaceItemGridWidget::syncItemEntries(const ReplaceDialogRenderContext &ctx,
                                            const ReplaceGridToolbarState &toolbar,
                                            std::span<const uint16_t> item_ids) {
  const std::string_view q = MapEditor::Utils::trimAsciiWhitespace(toolbar.filterText());
  const uint64_t hash = sampleSpanHash(item_ids, [](uint16_t id) noexcept { return uint64_t{id}; });
  if (!prepareSyncCache(1u, item_ids.data(), item_ids.size(), hash, ctx, toolbar, q)) return;
  for (const uint16_t id : item_ids) {
    if (id < 100u) continue;
    const Domain::ItemType *t = ctx.item_store ? ctx.item_store->getItemTypeByServerId(id) : nullptr;
    if (matchesItemFilter(id, t, q)) {
      entries_.push_back({id, nullptr, -1.0f, false, formatRawDisplayName(id, t)});
    }
  }
  finalizeSyncedEntries(toolbar, false);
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
  if (!prepareSyncCache(2u, matches.data(), matches.size(), hash, ctx, toolbar, q)) return;
  for (const auto &m : matches) {
    if (m.item_id < 100u) continue;
    const Domain::ItemType *t = ctx.item_store ? ctx.item_store->getItemTypeByServerId(m.item_id) : nullptr;
    if (matchesItemFilter(m.item_id, t, q)) {
      entries_.push_back({m.item_id, nullptr, m.score, true, formatRawDisplayName(m.item_id, t)});
    }
  }
  finalizeSyncedEntries(toolbar, false);
}

void ReplaceItemGridWidget::syncBrushEntries(const ReplaceDialogRenderContext &ctx,
                                             const ReplaceGridToolbarState &toolbar,
                                             std::span<const Brushes::IBrush *const> brushes) {
  const std::string_view q = MapEditor::Utils::trimAsciiWhitespace(toolbar.filterText());
  const uint64_t hash = sampleSpanHash(brushes, [](const Brushes::IBrush *b) noexcept {
    return reinterpret_cast<uintptr_t>(b);
  });
  if (!prepareSyncCache(3u, brushes.data(), brushes.size(), hash, ctx, toolbar, q)) return;
  for (const Brushes::IBrush *b : brushes) {
    if (matchesBrushFilter(b, ctx.item_store, q)) {
      entries_.push_back({b->getPreviewItemId(), b, -1.0f, false, b->getName()});
    }
  }
  finalizeSyncedEntries(toolbar, true);
}

void ReplaceItemGridWidget::handleCellDragDropSource(int index, const FilteredEntry &entry) {
  if (!ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) return;
  const size_t idx = static_cast<size_t>(index);
  if (idx < selected_flags_.size() && selected_flags_[idx] == 0u) {
    std::fill(selected_flags_.begin(), selected_flags_.end(), uint8_t{0u});
    selected_flags_[idx] = 1u;
    selection_anchor_ = index;
  }
  drag_ids_scratch_.clear();
  for (size_t k = 0u; k < entries_.size() && k < selected_flags_.size(); ++k) {
    if (selected_flags_[k] != 0u && entries_[k].item_id != 0u) {
      drag_ids_scratch_.push_back(entries_[k].item_id);
      if (drag_ids_scratch_.size() >= kMaxReplaceDragItems) break;
    }
  }
  if (drag_ids_scratch_.empty() && entry.item_id != 0u) drag_ids_scratch_.push_back(entry.item_id);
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
  const float slot_h = cell_w;
  const bool reserve_score_strip = !is_brush_mode && show_score_chips;
  const float score_strip_h = reserve_score_strip ? similarityScoreStripHeight() : 0.0f;
  const float label_h = toolbar.show_labels ? paletteGridLabelHeight() : 0.0f;
  const float cell_h = slot_h + score_strip_h + label_h;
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
      {
        Typography::ScopedFont small_font(Typography::Role::Small);
        ImGui::PushTextWrapPos(std::max(120.0f, ImGui::GetContentRegionAvail().x - 10.0f));
        ImGui::TextColored(SC::MutedText(), "%.*s", static_cast<int>(empty_message.size()),
                           empty_message.data());
        ImGui::PopTextWrapPos();
      }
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

            if (!is_brush_mode && allow_drag) handleCellDragDropSource(i, entry);

            const bool selected =
                is_brush_mode ? (selected_brush_in_out && *selected_brush_in_out == entry.brush)
                              : (static_cast<size_t>(i) < selected_flags_.size() &&
                                 selected_flags_[static_cast<size_t>(i)] != 0u);
            const SlotVisuals vis =
                resolveSlotVisuals(ctx, entry.item_id, is_brush_mode ? entry.brush : nullptr,
                                   hovered, anim_ms);
            const ImVec2 slot_max =
                reserve_score_strip ? ImVec2(c_max.x, c_min.y + slot_h) : c_max;
            renderGridSlot(dl, {.cellMin = c_min, .cellMax = slot_max, .iconSize = icon_sz,
                                .preview = &vis.preview, .label = entry.label,
                                .dogEarCategory = vis.dog_ear, .indicator = vis.indicator,
                                .showLabels = !reserve_score_strip && toolbar.show_labels,
                                .showDogEar = toolbar.show_brush_indicator,
                                .showDecayBadge = vis.show_decay, .selected = selected,
                                .hovered = hovered},
                           slot_colors);
            if (reserve_score_strip) {
              const float score_y0 = c_min.y + slot_h;
              const float score_y1 = score_y0 + score_strip_h;
              if (entry.has_score && entry.score >= 0.0f) {
                drawSimilarityScoreCaption(dl, ImVec2(c_min.x, score_y0),
                                           ImVec2(c_max.x, score_y1), entry.score);
              }
              if (toolbar.show_labels) {
                drawCaptionItemLabel(dl, c_min.x, c_max.x, score_y1, c_max.y,
                                     entry.label, slot_colors);
              }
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
