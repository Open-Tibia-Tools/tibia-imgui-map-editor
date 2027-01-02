#include "Presentation/Overlays/Cards/MapCardOverlay.h"

#include "Core/Config.h"
#include "Core/FlatHashMap.h"
#include "Core/Tooltips/MapCardLodPolicy.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/ITileOverrideProvider.h"
#include "Presentation/Overlays/Cards/MapCardHudPainter.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Services/Tooltips/Providers/HouseCardProvider.h"
#include "Services/Tooltips/Providers/ZoneCardProvider.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Theme.h"
#include "UI/Widgets/PaletteTooltipPainter.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <string>

namespace MapEditor::Presentation {
namespace {

constexpr float kBaseAnchorGap = 8.0f;
constexpr float kBaseStackGap = 6.0f;
constexpr float kBaseMapCardMinWidth = 160.0f;
constexpr float kBaseMapCardTextMinWidth = 220.0f;
constexpr float kBaseMapCardMaxWidth = 260.0f;
constexpr float kHoverLiftPx = 5.0f;
constexpr double kHoverAnimDurationSec = 0.120;
constexpr size_t kDeckCollapseThreshold = 3u;
constexpr size_t kMaxCollapsedSpines = 3u;
constexpr float kDeckSpinePeekPx = 16.0f;
constexpr double kDeckExpandAnimDurationSec = 0.140;
constexpr float kDeckHysteresisPadPx = 8.0f;
constexpr float kPerStackedCardCullPadY = 260.0f;
constexpr float kCullPadAbovePx = 64.0f;

[[nodiscard]] float resolveDpiScale() noexcept {
  if (ImGui::GetCurrentContext() == nullptr) return 1.0f;
  const float raw = ImGui::GetStyle().FontScaleDpi;
  return (std::isfinite(raw) && raw > 0.0f) ? std::max(0.5f, raw) : 1.0f;
}

[[nodiscard]] double resolveNowSeconds(const MapCardRenderParams &params) noexcept {
  if (params.now_seconds.has_value()) return *params.now_seconds;
  return (ImGui::GetCurrentContext() != nullptr) ? ImGui::GetTime() : 0.0;
}

[[nodiscard]] bool pointInRect(const glm::vec2 &p, const UI::TooltipRectF &r) noexcept {
  return p.x >= r.x && p.x <= r.x + r.w && p.y >= r.y && p.y <= r.y + r.h;
}

[[nodiscard]] UI::TooltipRectF padRect(const UI::TooltipRectF &r, float pad) noexcept {
  return {r.x - pad, r.y - pad, r.w + pad * 2.0f, r.h + pad * 2.0f};
}

[[nodiscard]] UI::TooltipRectF unionRect(const UI::TooltipRectF &a,
                                         const UI::TooltipRectF &b) noexcept {
  if (a.w <= 0.0f || a.h <= 0.0f) return b;
  if (b.w <= 0.0f || b.h <= 0.0f) return a;
  const float min_x = std::min(a.x, b.x);
  const float min_y = std::min(a.y, b.y);
  return {min_x, min_y, std::max(a.x + a.w, b.x + b.w) - min_x,
          std::max(a.y + a.h, b.y + b.h) - min_y};
}

[[nodiscard]] UI::TooltipRectF effectiveCardRect(const UI::TooltipPointF &origin,
                                                 const UI::TooltipCardLayout *layout,
                                                 std::optional<float> clip_bottom_y,
                                                 float lift_y = 0.0f) noexcept {
  if (!layout) return {};
  const float vis_h = clip_bottom_y.has_value()
                          ? std::max(0.0f, *clip_bottom_y - origin.y)
                          : layout->height;
  return {origin.x, origin.y - lift_y, layout->width, vis_h};
}

[[nodiscard]] uint64_t computeCardToken(
    const CardHoverKey &key,
    const Services::Tooltips::MapCardEntry &entry) noexcept {
  uint64_t h = Core::splitMix64(
      (static_cast<uint64_t>(static_cast<uint32_t>(key.anchor.x)) << 32) |
      static_cast<uint64_t>(static_cast<uint32_t>(key.anchor.y)));
  h = Core::splitMix64(h ^ static_cast<uint64_t>(static_cast<uint16_t>(key.anchor.z)));
  uint64_t pid = 0xcbf29ce484222325ull;
  for (unsigned char c : key.provider_id) {
    pid ^= static_cast<uint64_t>(c);
    pid *= 0x100000001b3ull;
  }
  const uint64_t stable_id =
      entry.interaction.properties_target.instance_id != 0u
          ? entry.interaction.properties_target.instance_id
          : (entry.highlight_entity_id != 0u
                 ? static_cast<uint64_t>(entry.highlight_entity_id)
                 : static_cast<uint64_t>(key.sub_index_on_tile));
  h = Core::splitMix64(h ^ pid);
  h = Core::splitMix64(h ^ stable_id);
  return (h == 0u) ? 1u : h;
}

[[nodiscard]] bool isHighlightedEntry(const Services::Tooltips::MapCardEntry &entry,
                                      const MapCardRenderParams &params) noexcept {
  if (entry.highlight_entity_id == 0u) return false;
  if (entry.provider_id == Services::Tooltips::HouseCardProvider::kProviderId) {
    return params.active_house_id != 0u &&
           entry.highlight_entity_id == params.active_house_id;
  }
  if (entry.provider_id == Services::Tooltips::ZoneCardProvider::kProviderId) {
    return params.active_zone_id != 0u &&
           entry.highlight_entity_id == params.active_zone_id;
  }
  return false;
}

[[nodiscard]] float cubicEaseOut(float t) noexcept {
  const float inv = 1.0f - std::clamp(t, 0.0f, 1.0f);
  return 1.0f - inv * inv * inv;
}

} // namespace

MapCardOverlay::MapCardOverlay()
    : registry_(Services::Tooltips::MapCardRegistry::createDefaults()) {
  visible_cards_.reserve(64u);
  deck_scratch_.reserve(16u);
  frame_decks_.reserve(16u);
}

void MapCardOverlay::registerProvider(
    std::unique_ptr<Services::Tooltips::IMapCardProvider> provider) {
  registry_.registerProvider(std::move(provider));
  clearCache();
}

void MapCardOverlay::resetHoverState() noexcept {
  hovered_key_.reset();
  last_topmost_index_.reset();
  hover_start_sec_ = 0.0;
  hover_t_ = 0.0f;
  hover_ease_ = 0.0f;
}

void MapCardOverlay::resetDeckState() noexcept {
  expanded_deck_anchor_.reset();
  deck_expand_start_sec_ = 0.0;
  deck_expand_t_ = 0.0f;
  deck_expand_ease_ = 0.0f;
}

void MapCardOverlay::clearCache() noexcept {
  cache_.clear();
  layout_cache_key_ = {};
  cached_layouts_.clear();
  layout_rebuild_count_ = 0u;
  visible_cards_.clear();
  deck_scratch_.clear();
  frame_decks_.clear();
  last_hud_layout_.clear();
  pinned_card_token_.reset();
  resetHoverState();
  resetDeckState();
}

bool MapCardOverlay::isPointOverFilterHud(const glm::vec2 &screen_pos) const noexcept {
  return last_hud_layout_.hitTest(screen_pos).kind != MapCardHudHitKind::None;
}

bool MapCardOverlay::handleFilterHudClick(const glm::vec2 &screen_pos,
                                          Services::ViewSettings &view_settings,
                                          uint8_t &out_slot) noexcept {
  return applyMapCardHudClick(last_hud_layout_, screen_pos, view_settings, out_slot);
}

void MapCardOverlay::setPinnedMapCard(std::optional<uint64_t> card_token) noexcept {
  pinned_card_token_ =
      (card_token.has_value() && *card_token != 0u) ? card_token : std::nullopt;
}

void MapCardOverlay::renderHudIfVisible(const MapCardRenderParams &params,
                                        const UI::TooltipRectF &viewport,
                                        float dpi_scale, bool is_light_theme) {
  const Core::Tooltips::MapCardChordHudState hud =
      params.chord_hud.has_value() ? *params.chord_hud : chord_hud_state_;
  if (!hud.visible || !params.draw_list || !params.view_settings ||
      viewport.w <= 0.0f || viewport.h <= 0.0f) {
    last_hud_layout_.clear();
    return;
  }
  const auto slots = registry_.getRegisteredSlots();
  computeMapCardFilterHudLayout(viewport, slots, *params.view_settings, hud,
                                dpi_scale, last_hud_layout_);
  if (!last_hud_layout_.visible) return;
  params.draw_list->PushClipRect({viewport.x, viewport.y},
                                 {viewport.x + viewport.w, viewport.y + viewport.h}, true);
  renderMapCardFilterHud(params.draw_list, last_hud_layout_, slots, *params.view_settings,
                         hud, params.mouse_pos, params.canvas_hovered, is_light_theme,
                         dpi_scale);
  params.draw_list->PopClipRect();
}

std::optional<size_t>
MapCardOverlay::hitTestCardsReversePaintOrder(const glm::vec2 &pt) const noexcept {
  // Match render() paint order in reverse: expanded decks sit above standard cards.
  for (const bool expanded_pass : {true, false}) {
    for (size_t i = visible_cards_.size(); i-- > 0;) {
      const BufferedCard &bc = visible_cards_[i];
      if (bc.in_expanded_deck != expanded_pass) continue;
      if (pointInRect(pt, effectiveCardRect(bc.base_origin, bc.layout, bc.clip_bottom_y))) {
        return i;
      }
    }
  }
  return std::nullopt;
}

std::optional<UI::MapCardHitInfo>
MapCardOverlay::hitTestMapCard(const glm::vec2 &screen_pos) const {
  if (visible_cards_.empty()) return std::nullopt;
  auto makeHit = [](const BufferedCard &bc) -> UI::MapCardHitInfo {
    return {bc.hover_key.anchor, std::string(bc.hover_key.provider_id), bc.card_token,
            bc.entry ? bc.entry->interaction : Services::Tooltips::MapCardInteraction{}};
  };
  if (last_topmost_index_.has_value() && *last_topmost_index_ < visible_cards_.size()) {
    const BufferedCard &top = visible_cards_[*last_topmost_index_];
    const float lift_y = std::round(kHoverLiftPx * last_dpi_scale_ * hover_ease_);
    if (pointInRect(screen_pos, effectiveCardRect(top.base_origin, top.layout,
                                                  top.clip_bottom_y, lift_y))) {
      return makeHit(top);
    }
  }
  if (const auto idx = hitTestCardsReversePaintOrder(screen_pos)) {
    return makeHit(visible_cards_[*idx]);
  }
  return std::nullopt;
}

std::optional<size_t>
MapCardOverlay::updateDeckExpansionState(const MapCardRenderParams &params,
                                         float dpi_scale, double now_sec) noexcept {
  if (frame_decks_.empty()) {
    resetDeckState();
    return std::nullopt;
  }
  for (size_t i = 0u; i < frame_decks_.size(); ++i) {
    if (frame_decks_[i].has_pinned_card) {
      expanded_deck_anchor_ = frame_decks_[i].anchor;
      deck_expand_t_ = 1.0f;
      deck_expand_ease_ = 1.0f;
      return i;
    }
  }
  if (!params.canvas_hovered) {
    resetDeckState();
    return std::nullopt;
  }

  std::optional<size_t> target_deck;
  const float hyst_pad = kDeckHysteresisPadPx * dpi_scale;
  if (expanded_deck_anchor_.has_value()) {
    for (size_t i = 0u; i < frame_decks_.size(); ++i) {
      if (frame_decks_[i].anchor == *expanded_deck_anchor_ &&
          pointInRect(params.mouse_pos,
                      padRect(frame_decks_[i].expanded_union, hyst_pad))) {
        target_deck = i;
        break;
      }
    }
  }
  if (!target_deck.has_value()) {
    for (size_t i = frame_decks_.size(); i-- > 0;) {
      if (pointInRect(params.mouse_pos, frame_decks_[i].collapsed_union)) {
        target_deck = i;
        break;
      }
    }
  }
  if (!target_deck.has_value()) {
    resetDeckState();
    return std::nullopt;
  }

  const Domain::Position anchor = frame_decks_[*target_deck].anchor;
  if (!expanded_deck_anchor_.has_value() || *expanded_deck_anchor_ != anchor) {
    expanded_deck_anchor_ = anchor;
    deck_expand_start_sec_ = now_sec;
    deck_expand_t_ = 0.0f;
    deck_expand_ease_ = 0.0f;
  }
  if (params.ui_animation_mode == UiAnimationMode::Off) {
    deck_expand_t_ = 1.0f;
    deck_expand_ease_ = 1.0f;
  } else {
    if (now_sec < deck_expand_start_sec_) deck_expand_start_sec_ = now_sec;
    deck_expand_t_ = std::clamp(
        static_cast<float>((now_sec - deck_expand_start_sec_) /
                           kDeckExpandAnimDurationSec),
        0.0f, 1.0f);
    deck_expand_ease_ = cubicEaseOut(deck_expand_t_);
  }
  return target_deck;
}

std::optional<size_t>
MapCardOverlay::updateHoverState(const MapCardRenderParams &params, float dpi_scale,
                                 double now_sec) noexcept {
  if (visible_cards_.empty()) {
    resetHoverState();
    return std::nullopt;
  }
  if (pinned_card_token_.has_value()) {
    for (size_t i = 0u; i < visible_cards_.size(); ++i) {
      if (visible_cards_[i].card_token == *pinned_card_token_) {
        hovered_key_ = visible_cards_[i].hover_key;
        hover_t_ = 1.0f;
        hover_ease_ = 1.0f;
        return i;
      }
    }
  }
  if (!params.canvas_hovered) {
    resetHoverState();
    return std::nullopt;
  }

  std::optional<size_t> hovered_index;
  if (hovered_key_.has_value()) {
    for (size_t i = 0u; i < visible_cards_.size(); ++i) {
      const BufferedCard &bc = visible_cards_[i];
      if (bc.hover_key != *hovered_key_) continue;
      const float lift_y = std::round(kHoverLiftPx * dpi_scale * hover_ease_);
      const auto base_r = effectiveCardRect(bc.base_origin, bc.layout, bc.clip_bottom_y);
      const auto lift_r =
          effectiveCardRect(bc.base_origin, bc.layout, bc.clip_bottom_y, lift_y);
      if (pointInRect(params.mouse_pos, unionRect(base_r, lift_r))) hovered_index = i;
      break;
    }
  }
  if (!hovered_index.has_value()) {
    hovered_index = hitTestCardsReversePaintOrder(params.mouse_pos);
  }
  if (!hovered_index.has_value()) {
    resetHoverState();
    return std::nullopt;
  }

  const CardHoverKey &target_key = visible_cards_[*hovered_index].hover_key;
  if (!hovered_key_.has_value() || *hovered_key_ != target_key) {
    hovered_key_ = target_key;
    hover_start_sec_ = now_sec;
    hover_t_ = 0.0f;
    hover_ease_ = 0.0f;
  }
  if (params.ui_animation_mode == UiAnimationMode::Off) {
    hover_t_ = 1.0f;
    hover_ease_ = 1.0f;
  } else {
    if (now_sec < hover_start_sec_) hover_start_sec_ = now_sec;
    hover_t_ = std::clamp(
        static_cast<float>((now_sec - hover_start_sec_) / kHoverAnimDurationSec), 0.0f,
        1.0f);
    hover_ease_ = cubicEaseOut(hover_t_);
  }
  return hovered_index;
}

void MapCardOverlay::render(const MapCardRenderParams &params) {
  visible_cards_.clear();
  frame_decks_.clear();

  const float dpi_scale = resolveDpiScale();
  last_dpi_scale_ = dpi_scale;
  const bool is_light_theme = SemanticColors::IsLightTheme();

  if (!params.draw_list || !params.camera || !params.view_settings) {
    last_hud_layout_.clear();
    resetHoverState();
    resetDeckState();
    return;
  }

  const glm::vec2 vp_pos = params.camera->getViewportPos();
  const glm::vec2 vp_size = params.camera->getViewportSize();
  const UI::TooltipRectF viewport{vp_pos.x, vp_pos.y, vp_size.x, vp_size.y};
  if (vp_size.x <= 0.0f || vp_size.y <= 0.0f) {
    last_hud_layout_.clear();
    resetHoverState();
    resetDeckState();
    return;
  }

  if (!params.map || !params.view_settings->show_tooltips ||
      params.view_settings->show_as_minimap || lod_mode_) {
    resetHoverState();
    resetDeckState();
    renderHudIfVisible(params, viewport, dpi_scale, is_light_theme);
    return;
  }

  const float zoom = params.camera->getZoom();
  const auto zoom_tier = Core::Tooltips::resolveMapCardZoomTier(zoom);
  if (zoom_tier == Core::Tooltips::MapCardZoomTier::Hidden) {
    resetHoverState();
    resetDeckState();
    renderHudIfVisible(params, viewport, dpi_scale, is_light_theme);
    return;
  }

  const float tile_px = Config::Rendering::TILE_SIZE * zoom;
  const float safe_tile_px = std::max(1.0f, tile_px);
  const int32_t pad_tiles_x = std::clamp(
      static_cast<int32_t>(std::ceil((UI::kTooltipCullPadX * dpi_scale) / safe_tile_px)),
      1, 28);
  const int32_t pad_tiles_y_above = std::clamp(
      static_cast<int32_t>(std::ceil((kCullPadAbovePx * dpi_scale) / safe_tile_px)),
      1, 12);
  const int32_t pad_tiles_y_below = std::clamp(
      static_cast<int32_t>(std::ceil((UI::kTooltipCullPadY * dpi_scale) / safe_tile_px)),
      2, 48);

  const Domain::Position tl = params.camera->screenToTile(vp_pos);
  const Domain::Position br = params.camera->screenToTile(vp_pos + vp_size);
  const Services::Tooltips::MapCardRegion vp_region{
      .floor = static_cast<int16_t>(params.camera->getCurrentFloor()),
      .min_x = std::max<int32_t>(0, std::min(tl.x, br.x) - pad_tiles_x),
      .min_y = std::max<int32_t>(0, std::min(tl.y, br.y) - pad_tiles_y_above),
      .max_x = std::min<int32_t>(65535, std::max(tl.x, br.x) + pad_tiles_x),
      .max_y = std::min<int32_t>(65535, std::max(tl.y, br.y) + pad_tiles_y_below),
  };
  const Services::Tooltips::MapCardRuntimeFlags runtime_flags{
      .is_zone_brush_active = params.is_zone_brush_active,
      .active_house_id = params.active_house_id,
      .active_zone_id = params.active_zone_id,
      .show_as_minimap = params.view_settings->show_as_minimap,
  };

  const auto cards = cache_.ensureRegion(registry_, *params.map, params.client_data,
                                         *params.view_settings, runtime_flags, vp_region,
                                         zoom_tier);
  if (cards.empty()) {
    resetHoverState();
    resetDeckState();
    renderHudIfVisible(params, viewport, dpi_scale, is_light_theme);
    return;
  }

  // Dear ImGui v1.93.1 auto-scales textMetrics and CalcTextSize by FontScaleDpi.
  const UI::TooltipTextMetrics text_metrics = UI::queryTooltipTextMetricsImGui();
  const LayoutCacheKey next_key{
      .assemble_count = cache_.getAssembleCount(),
      .data_ptr = cards.data(),
      .count = cards.size(),
      .dpi_scale = dpi_scale,
      .title_line_h = text_metrics.titleLineHeight,
      .small_line_h = text_metrics.smallLineHeight,
  };
  if (next_key != layout_cache_key_ || cached_layouts_.size() != cards.size()) {
    auto measure_fn = [](UI::TooltipTextRole role, std::string_view text) {
      return UI::measureTooltipTextImGui(role, text);
    };
    cached_layouts_.clear();
    cached_layouts_.reserve(cards.size());
    for (const auto &entry : cards) {
      const float min_w = entry.card.readableText.empty()
                              ? (kBaseMapCardMinWidth * dpi_scale)
                              : (kBaseMapCardTextMinWidth * dpi_scale);
      cached_layouts_.push_back(UI::computeTooltipCardLayout(
          entry.card, measure_fn, dpi_scale,
          {.tileSize = 32.0f,
           .textMetrics = text_metrics,
           .minCardWidth = min_w,
           .maxCardWidth = std::max(min_w, kBaseMapCardMaxWidth * dpi_scale),
           .stackSectionsVertically = true,
           .compactHeader = true}));
    }
    layout_cache_key_ = next_key;
    ++layout_rebuild_count_;
  }

  const float anchor_gap = std::round(kBaseAnchorGap * dpi_scale);
  const float stack_gap = std::round(kBaseStackGap * dpi_scale);
  const float spine_peek = std::round(kDeckSpinePeekPx * dpi_scale);
  const int64_t elapsed_ms = params.anim_ticks ? params.anim_ticks->global_ms : 0;
  const double now_sec = resolveNowSeconds(params);
  const float cull_pad_x = UI::kTooltipCullPadX * dpi_scale;
  const float cull_pad_above = kCullPadAbovePx * dpi_scale;

  size_t idx = 0u;
  while (idx < cards.size()) {
    const Domain::Position anchor = cards[idx].anchor;
    size_t run_end = idx + 1u;
    while (run_end < cards.size() && cards[run_end].anchor == anchor) ++run_end;

    if (params.tile_overrides != nullptr &&
        params.tile_overrides->resolveOverride(anchor.x, anchor.y, anchor.z).kind !=
            Domain::TileOverrideKind::None) {
      idx = run_end;
      continue;
    }

    const size_t run_len = run_end - idx;
    const glm::vec2 tile_screen = params.camera->tileToScreen(anchor);
    const float anchor_cx = tile_screen.x + tile_px * 0.5f;
    const float tile_top_y = tile_screen.y;
    const float cull_pad_below =
        std::max(UI::kTooltipCullPadY,
                 static_cast<float>(run_len) * kPerStackedCardCullPadY) *
        dpi_scale;

    if (anchor_cx < viewport.x - cull_pad_x ||
        anchor_cx > viewport.x + viewport.w + cull_pad_x ||
        tile_top_y < viewport.y - cull_pad_above ||
        tile_top_y > viewport.y + viewport.h + cull_pad_below) {
      idx = run_end;
      continue;
    }

    if (run_len < kDeckCollapseThreshold) {
      float cursor_bottom = tile_top_y - anchor_gap;
      uint32_t sub_idx = 0u;
      for (size_t k = idx; k < run_end; ++k, ++sub_idx) {
        const auto &entry = cards[k];
        const UI::TooltipCardLayout &layout = cached_layouts_[k];
        if (layout.width <= 4.0f || layout.height <= 4.0f) continue;
        const float origin_x = std::floor(anchor_cx - layout.width * 0.5f);
        const float origin_y = std::floor(cursor_bottom - layout.height);
        cursor_bottom = origin_y - stack_gap;
        if (!UI::doesTooltipRectIntersectViewport(
                {origin_x, origin_y, layout.width, layout.height}, viewport)) {
          continue;
        }
        const CardHoverKey hover_key{anchor, entry.provider_id, sub_idx};
        visible_cards_.push_back(BufferedCard{
            .hover_key = hover_key,
            .card_token = computeCardToken(hover_key, entry),
            .entry = &entry,
            .layout = &layout,
            .base_origin = {origin_x, origin_y},
            .collapsed_y = origin_y,
            .expanded_y = origin_y,
            .front_bottom_y = origin_y + layout.height,
            .highlight_active = isHighlightedEntry(entry, params),
        });
      }
      idx = run_end;
      continue;
    }

    // 3+ cards: Accordion Deck Stack (front anchor card = cards[run_end - 1]).
    deck_scratch_.clear();
    for (size_t d = 0u; d < run_len; ++d) {
      const size_t k = run_end - 1u - d;
      const auto &entry = cards[k];
      const UI::TooltipCardLayout &layout = cached_layouts_[k];
      if (layout.width <= 4.0f || layout.height <= 4.0f) continue;
      const CardHoverKey hover_key{anchor, entry.provider_id,
                                   static_cast<uint32_t>(k - idx)};
      deck_scratch_.push_back(BufferedCard{
          .hover_key = hover_key,
          .card_token = computeCardToken(hover_key, entry),
          .entry = &entry,
          .layout = &layout,
          .deck_depth = d,
          .is_deck_member = true,
          .highlight_active = isHighlightedEntry(entry, params),
      });
    }
    if (deck_scratch_.empty()) {
      idx = run_end;
      continue;
    }

    const float front_y =
        std::floor(tile_top_y - anchor_gap - deck_scratch_[0].layout->height);
    const float front_bottom_y = front_y + deck_scratch_[0].layout->height;
    float exp_cursor_y = front_y;
    UI::TooltipRectF collapsed_union{};
    UI::TooltipRectF expanded_union{};
    bool has_pinned = false;

    for (size_t d = 0u; d < deck_scratch_.size(); ++d) {
      BufferedCard &dc = deck_scratch_[d];
      dc.deck_depth = d;
      dc.base_origin.x = std::floor(anchor_cx - dc.layout->width * 0.5f);
      dc.front_bottom_y = front_bottom_y;
      if (d == 0u) {
        dc.collapsed_y = front_y;
        dc.expanded_y = front_y;
        dc.deck_hidden_count = static_cast<uint32_t>(deck_scratch_.size() - 1u);
        dc.deck_pill_alpha = 1.0f;
      } else {
        dc.collapsed_y = std::floor(
            front_y -
            static_cast<float>(std::min<size_t>(d, kMaxCollapsedSpines)) * spine_peek);
        dc.expanded_y = std::floor(exp_cursor_y - stack_gap - dc.layout->height);
        exp_cursor_y = dc.expanded_y;
        dc.clip_bottom_y = std::min(dc.collapsed_y + dc.layout->height, front_bottom_y);
      }
      dc.base_origin.y = dc.collapsed_y;
      collapsed_union = unionRect(
          collapsed_union,
          effectiveCardRect(dc.base_origin, dc.layout, dc.clip_bottom_y));
      expanded_union = unionRect(
          expanded_union,
          {dc.base_origin.x, dc.expanded_y, dc.layout->width, dc.layout->height});
      if (pinned_card_token_.has_value() && dc.card_token == *pinned_card_token_) {
        has_pinned = true;
      }
    }

    if (UI::doesTooltipRectIntersectViewport(collapsed_union, viewport) ||
        UI::doesTooltipRectIntersectViewport(expanded_union, viewport)) {
      const size_t start_idx = visible_cards_.size();
      for (size_t d = deck_scratch_.size(); d-- > 0;) {
        visible_cards_.push_back(deck_scratch_[d]);
      }
      frame_decks_.push_back({anchor, start_idx, deck_scratch_.size(), collapsed_union,
                              expanded_union, has_pinned});
    }
    idx = run_end;
  }

  if (const auto expanded_deck_idx =
          updateDeckExpansionState(params, dpi_scale, now_sec)) {
    const DeckSpan &ds = frame_decks_[*expanded_deck_idx];
    const float t = deck_expand_ease_;
    for (size_t i = ds.start_idx; i < ds.start_idx + ds.count; ++i) {
      BufferedCard &bc = visible_cards_[i];
      bc.in_expanded_deck = true;
      bc.base_origin.y = std::floor(std::lerp(bc.collapsed_y, bc.expanded_y, t));
      if (bc.deck_depth == 0u) {
        bc.clip_bottom_y.reset();
        bc.deck_pill_alpha = 1.0f - t;
      } else if (t >= 0.999f) {
        bc.clip_bottom_y.reset();
      } else {
        const float full_bottom = bc.base_origin.y + bc.layout->height;
        bc.clip_bottom_y = std::lerp(std::min(full_bottom, bc.front_bottom_y),
                                     full_bottom, t);
      }
    }
  }

  const std::optional<size_t> hovered_index =
      updateHoverState(params, dpi_scale, now_sec);
  last_topmost_index_ = hovered_index;

  params.draw_list->PushClipRect({vp_pos.x, vp_pos.y},
                                 {vp_pos.x + vp_size.x, vp_pos.y + vp_size.y}, true);

  auto drawCard = [&](const BufferedCard &bc, float lift_y, float hover_prog) {
    if (!bc.layout || !UI::doesTooltipRectIntersectViewport(
                          effectiveCardRect(bc.base_origin, bc.layout, bc.clip_bottom_y,
                                            lift_y),
                          viewport)) {
      return;
    }
    const UI::TooltipPaintContext paint_ctx{
        .spriteManager = params.sprite_manager,
        .clientData = params.client_data,
        .uiAnimationMode = params.ui_animation_mode,
        .elapsedMs = elapsed_ms,
        .tooltipShownElapsedMs = static_cast<double>(elapsed_ms),
        .isLightTheme = is_light_theme,
        .dpiScale = dpi_scale,
        .highlightActive = bc.highlight_active,
        .hoverProgress = hover_prog,
        .clipBottomY = bc.clip_bottom_y.has_value()
                           ? std::optional<float>{*bc.clip_bottom_y - lift_y}
                           : std::nullopt,
    };
    const ImVec2 card_origin(bc.base_origin.x, bc.base_origin.y - lift_y);
    UI::renderTooltipLayout(params.draw_list, card_origin, bc.entry->card, *bc.layout,
                            paint_ctx);
    if (bc.deck_hidden_count > 0u && bc.deck_pill_alpha > 0.01f) {
      UI::drawMapCardDeckCountPill(params.draw_list, card_origin, bc.layout->width,
                                   bc.deck_hidden_count, bc.deck_pill_alpha,
                                   is_light_theme, dpi_scale);
    }
  };

  for (const bool expanded_pass : {false, true}) {
    for (size_t i = 0u; i < visible_cards_.size(); ++i) {
      if (visible_cards_[i].in_expanded_deck != expanded_pass ||
          (hovered_index.has_value() && i == *hovered_index)) {
        continue;
      }
      drawCard(visible_cards_[i], 0.0f, 0.0f);
    }
  }
  if (hovered_index.has_value()) {
    const float lift_y = std::round(kHoverLiftPx * dpi_scale * hover_ease_);
    drawCard(visible_cards_[*hovered_index], lift_y, hover_ease_);
  }

  params.draw_list->PopClipRect();
  renderHudIfVisible(params, viewport, dpi_scale, is_light_theme);
}

} // namespace MapEditor::Presentation
