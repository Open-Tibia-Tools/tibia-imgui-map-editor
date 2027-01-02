#pragma once

#include "Core/Tooltips/MapCardFilterSlot.h"
#include "Core/UiAnimationMode.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/Cards/MapCardHudPainter.h"
#include "Services/Tooltips/MapCardCache.h"
#include "Services/Tooltips/MapCardRegistry.h"
#include "Services/Tooltips/MapCardTypes.h"
#include "UI/Helpers/BrushTooltipLayout.h"
#include "UI/Map/IMapOverlayHost.h"
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

struct ImDrawList;

namespace MapEditor::Domain {
class ChunkedMap;
class ICoordinateTransformer;
class ITileOverrideProvider;
} // namespace MapEditor::Domain

namespace MapEditor::Rendering {
struct AnimationTicks;
} // namespace MapEditor::Rendering

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace MapEditor::Services

namespace MapEditor::Presentation {

struct CardHoverKey {
  Domain::Position anchor{};
  std::string_view provider_id{};
  uint32_t sub_index_on_tile = 0u;

  [[nodiscard]] bool operator==(const CardHoverKey &) const noexcept = default;
};

struct MapCardRenderParams {
  ImDrawList *draw_list = nullptr;
  const Domain::ICoordinateTransformer *camera = nullptr;
  const Domain::ChunkedMap *map = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::ViewSettings *view_settings = nullptr;
  const Rendering::AnimationTicks *anim_ticks = nullptr;
  const Domain::ITileOverrideProvider *tile_overrides = nullptr;
  uint32_t active_house_id = 0;
  uint16_t active_zone_id = 0;
  bool is_zone_brush_active = false;
  glm::vec2 mouse_pos{0.0f, 0.0f};
  bool canvas_hovered = false;
  UiAnimationMode ui_animation_mode = UiAnimationMode::OnHover;
  std::optional<double> now_seconds{};
  std::optional<Core::Tooltips::MapCardChordHudState> chord_hud{};
};

/**
 * Renders modular Redux-style map cards backed by Services::Tooltips::MapCardCache.
 * Tiles with 1-2 cards render separate vertically stacked cards; tiles with 3+
 * cards collapse into an Accordion Deck Stack (front card + up to 3 peeking
 * spines + "+N" pill) that smoothly fans upward on hover with gap-bridging
 * hysteresis. Also renders the top-right Hold-Y filter legend HUD even when
 * cards are muted or zoomed out.
 */
class MapCardOverlay {
public:
  MapCardOverlay();

  void registerProvider(
      std::unique_ptr<Services::Tooltips::IMapCardProvider> provider);

  void clearCache() noexcept;

  void setLODMode(bool enabled) noexcept { lod_mode_ = enabled; }

  void setChordHudState(
      const Core::Tooltips::MapCardChordHudState &state) noexcept {
    chord_hud_state_ = state;
  }

  void render(const MapCardRenderParams &params);

  [[nodiscard]] const Services::Tooltips::MapCardCache &
  getCache() const noexcept {
    return cache_;
  }

  [[nodiscard]] const Services::Tooltips::MapCardRegistry &
  getRegistry() const noexcept {
    return registry_;
  }

  [[nodiscard]] std::optional<UI::MapCardHitInfo>
  hitTestMapCard(const glm::vec2 &screen_pos) const;

  [[nodiscard]] bool
  isPointOverFilterHud(const glm::vec2 &screen_pos) const noexcept;

  [[nodiscard]] bool handleFilterHudClick(const glm::vec2 &screen_pos,
                                          Services::ViewSettings &view_settings,
                                          uint8_t &out_slot) noexcept;

  [[nodiscard]] const MapCardHudLayout &getLastHudLayout() const noexcept {
    return last_hud_layout_;
  }

  void setPinnedMapCard(std::optional<uint64_t> card_token) noexcept;

  [[nodiscard]] std::optional<uint64_t> getPinnedMapCard() const noexcept {
    return pinned_card_token_;
  }

  [[nodiscard]] std::optional<CardHoverKey> getHoveredKey() const noexcept {
    return hovered_key_;
  }

  [[nodiscard]] float getHoverProgress() const noexcept { return hover_ease_; }

  [[nodiscard]] std::optional<Domain::Position>
  getExpandedDeckAnchor() const noexcept {
    return expanded_deck_anchor_;
  }

  [[nodiscard]] float getDeckExpandProgress() const noexcept {
    return deck_expand_ease_;
  }

  [[nodiscard]] size_t getLastVisibleCardCount() const noexcept {
    return visible_cards_.size();
  }

  [[nodiscard]] size_t getLayoutRebuildCount() const noexcept {
    return layout_rebuild_count_;
  }

private:
  struct LayoutCacheKey {
    size_t assemble_count = 0u;
    const Services::Tooltips::MapCardEntry *data_ptr = nullptr;
    size_t count = 0u;
    float dpi_scale = 1.0f;
    float title_line_h = 0.0f;
    float small_line_h = 0.0f;

    [[nodiscard]] bool operator==(const LayoutCacheKey &) const noexcept = default;
  };

  struct BufferedCard {
    CardHoverKey hover_key{};
    uint64_t card_token = 0u;
    const Services::Tooltips::MapCardEntry *entry = nullptr;
    const UI::TooltipCardLayout *layout = nullptr;
    UI::TooltipPointF base_origin{};
    float collapsed_y = 0.0f;
    float expanded_y = 0.0f;
    float front_bottom_y = 0.0f;
    std::optional<float> clip_bottom_y{};
    size_t deck_depth = 0u;
    bool is_deck_member = false;
    bool in_expanded_deck = false;
    uint32_t deck_hidden_count = 0u;
    float deck_pill_alpha = 0.0f;
    bool highlight_active = false;
  };

  struct DeckSpan {
    Domain::Position anchor{};
    size_t start_idx = 0u;
    size_t count = 0u;
    UI::TooltipRectF collapsed_union{};
    UI::TooltipRectF expanded_union{};
    bool has_pinned_card = false;
  };

  void resetHoverState() noexcept;
  void resetDeckState() noexcept;
  [[nodiscard]] std::optional<size_t>
  hitTestCardsReversePaintOrder(const glm::vec2 &pt) const noexcept;
  [[nodiscard]] std::optional<size_t>
  updateDeckExpansionState(const MapCardRenderParams &params, float dpi_scale,
                           double now_sec) noexcept;
  [[nodiscard]] std::optional<size_t>
  updateHoverState(const MapCardRenderParams &params, float dpi_scale,
                   double now_sec) noexcept;
  void renderHudIfVisible(const MapCardRenderParams &params,
                          const UI::TooltipRectF &viewport, float dpi_scale,
                          bool is_light_theme);

  Services::Tooltips::MapCardRegistry registry_;
  Services::Tooltips::MapCardCache cache_;
  bool lod_mode_ = false;
  Core::Tooltips::MapCardChordHudState chord_hud_state_{};
  MapCardHudLayout last_hud_layout_{};

  // Persistent layout cache keyed on assembled card buffer + DPI/font metrics.
  LayoutCacheKey layout_cache_key_{};
  std::vector<UI::TooltipCardLayout> cached_layouts_;
  size_t layout_rebuild_count_ = 0u;

  // Reusable per-frame buffers.
  std::vector<BufferedCard> visible_cards_;
  std::vector<BufferedCard> deck_scratch_;
  std::vector<DeckSpan> frame_decks_;
  float last_dpi_scale_ = 1.0f;
  std::optional<size_t> last_topmost_index_;

  // Anti-flicker hover pop-to-front state (~120 ms cubic ease-out lift).
  std::optional<uint64_t> pinned_card_token_;
  std::optional<CardHoverKey> hovered_key_;
  double hover_start_sec_ = 0.0;
  float hover_t_ = 0.0f;
  float hover_ease_ = 0.0f;

  // Accordion deck expansion state (~140 ms cubic ease-out).
  std::optional<Domain::Position> expanded_deck_anchor_;
  double deck_expand_start_sec_ = 0.0;
  float deck_expand_t_ = 0.0f;
  float deck_expand_ease_ = 0.0f;
};

} // namespace MapEditor::Presentation
