#pragma once

#include "Core/Tooltips/MapCardFilterSlot.h"
#include "UI/Helpers/BrushTooltipLayout.h"
#include <cstdint>
#include <glm/vec2.hpp>
#include <span>
#include <vector>

struct ImDrawList;

namespace MapEditor::Services {
struct ViewSettings;
} // namespace MapEditor::Services

namespace MapEditor::Presentation {

enum class MapCardHudHitKind : uint8_t {
  None = 0,
  Background,
  MasterSwitch,
  EnableAll,
  DisableAll,
  SlotRow,
};

struct MapCardHudHit {
  MapCardHudHitKind kind = MapCardHudHitKind::None;
  uint8_t slot = 0u;
};

struct MapCardHudRowRect {
  uint8_t slot = 0u;
  UI::TooltipRectF rect{};
};

struct MapCardHudMetrics {
  float scale = 1.0f;
  float pad = 0.0f;
  float swatch_sz = 0.0f;
  float col_gap = 0.0f;
  float title_h = 0.0f;
  float small_h = 0.0f;
  float pill_h = 0.0f;
  float header_h = 0.0f;
  float action_h = 0.0f;
  float row_h = 0.0f;
  float max_tag_w = 0.0f;
  float max_label_w = 0.0f;
  float state_pill_w = 0.0f;
  float master_pill_w = 0.0f;
  float prefix_pill_w = 0.0f;
  float header_divider_y = 0.0f;
  float rows_divider_y = 0.0f;
};

struct MapCardHudLayout {
  bool visible = false;
  UI::TooltipRectF card_rect{};
  UI::TooltipRectF master_pill_rect{};
  UI::TooltipRectF enable_all_rect{};
  UI::TooltipRectF disable_all_rect{};
  std::vector<MapCardHudRowRect> row_rects;
  MapCardHudMetrics metrics{};

  void clear() noexcept {
    visible = false;
    card_rect = {};
    master_pill_rect = {};
    enable_all_rect = {};
    disable_all_rect = {};
    row_rects.clear();
    metrics = {};
  }

  [[nodiscard]] MapCardHudHit hitTest(const glm::vec2 &pt) const noexcept;
};

void computeMapCardFilterHudLayout(
    const UI::TooltipRectF &viewport,
    std::span<const Core::Tooltips::MapCardSlotDescriptor> slots,
    const Services::ViewSettings &view_settings,
    const Core::Tooltips::MapCardChordHudState &hud_state, float dpi_scale,
    MapCardHudLayout &out_layout);

/**
 * Renders the top-right Hold-Y Map Cards filter legend HUD inside the canvas
 * viewport using the shared RPG 3-layer beveled tooltip chrome.
 */
void renderMapCardFilterHud(
    ImDrawList *dl, const MapCardHudLayout &layout,
    std::span<const Core::Tooltips::MapCardSlotDescriptor> slots,
    const Services::ViewSettings &view_settings,
    const Core::Tooltips::MapCardChordHudState &hud_state,
    const glm::vec2 &mouse_pos, bool canvas_hovered, bool is_light_theme,
    float dpi_scale);

bool applyMapCardHudClick(const MapCardHudLayout &layout, const glm::vec2 &pt,
                          Services::ViewSettings &view_settings,
                          uint8_t &out_slot) noexcept;

} // namespace MapEditor::Presentation
