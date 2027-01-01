#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include <imgui.h>

#include "Core/UiAnimationMode.h"
#include "Domain/Search/SearchTypes.h"
#include "UI/Widgets/PaletteSlotRenderer.h"

namespace MapEditor::Domain {
struct Outfit;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace MapEditor::Services

namespace MapEditor::UI::Widgets::Search {

inline constexpr float kContainerSlotSize = 32.0f;
inline constexpr float kContainerSlotStep = 36.0f;

/**
 * Pure layout result for a horizontal container-contents strip.
 * Headless-safe and constexpr-evaluable for unit tests.
 */
struct ContainerStripLayout {
  size_t visible_item_slots = 0;
  size_t overflow_count = 0;
  bool show_empty_placeholder = false;

  [[nodiscard]] constexpr bool
  operator==(const ContainerStripLayout &) const noexcept = default;
};

/**
 * Computes how many contained item slots fit inside available_width, reserving
 * one terminal slot for the "+N" overflow badge whenever not all items fit.
 */
[[nodiscard]] constexpr ContainerStripLayout
computeContainerStripLayout(float available_width, size_t item_count,
                            float slot_size = kContainerSlotSize,
                            float step = kContainerSlotStep) noexcept {
  if (item_count == 0) {
    return {.visible_item_slots = 0,
            .overflow_count = 0,
            .show_empty_placeholder = true};
  }
  if (!(slot_size > 0.0f) || !(step > 0.0f) || !(available_width >= slot_size)) {
    return {.visible_item_slots = 0,
            .overflow_count = item_count,
            .show_empty_placeholder = false};
  }
  const double extra =
      static_cast<double>(available_width) - static_cast<double>(slot_size);
  const double additional_slots = extra / static_cast<double>(step);
  if (additional_slots >= static_cast<double>(item_count - 1u)) {
    return {.visible_item_slots = item_count,
            .overflow_count = 0,
            .show_empty_placeholder = false};
  }
  const size_t max_slots = 1u + static_cast<size_t>(additional_slots);
  const size_t visible = max_slots > 0 ? (max_slots - 1u) : 0u;
  return {.visible_item_slots = visible,
          .overflow_count = item_count - visible,
          .show_empty_placeholder = false};
}

/**
 * Non-owning visual dependencies shared by search slot badges and result cards.
 * Resolve slot_colors once per frame via resolvePaletteSlotColors().
 */
struct SearchVisualContext {
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  UiAnimationMode animation_mode = UiAnimationMode::OnHover;
  int64_t elapsed_ms = 0;
  PaletteSlotColors slot_colors{};
};

/**
 * Hover feedback returned by renderContainerContentStrip() so the enclosing
 * container card avoids drawing a conflicting card-level tooltip.
 */
struct ContainerStripInteraction {
  std::optional<size_t> hovered_item_index;
  bool empty_slot_hovered = false;
  bool overflow_hovered = false;

  [[nodiscard]] constexpr bool anyHovered() const noexcept {
    return hovered_item_index.has_value() || empty_slot_hovered ||
           overflow_hovered;
  }
};

/**
 * Zero-collision, Redux-faithful semantic token colors for Search Result cards
 * and container strips. Every color achieves WCAG 2.x CR >= 5.0:1 across all 3
 * card surfaces (wellNormal, wellHover, wellSelected) on both Dark and Light
 * themes (all 16 editor themes, including LightRounded).
 */
struct SearchTokenColors {
  ImU32 teleport = 0;        // Dest: [x, y, z] - Redux Purple
  ImU32 unique_id = 0;       // UID: N          - Redux Blue
  ImU32 action_id = 0;       // AID: N          - Redux Orange
  ImU32 text_value = 0;      // Text: "..."     - Redux Gold / Warm Bronze-Gold
  ImU32 pickupable = 0;      // Pickupable      - Emerald Green
  ImU32 contained_in = 0;    // Inside <parent> - Distinct Teal-Cyan
  ImU32 creature_meta = 0;   // Creature info   - Sky-Cerulean Cyan
  ImU32 missing_ground = 0;  // Missing Ground  - Coral / Crimson Alert
  ImU32 meta_muted = 0;      // Position / #idx / (N matches) / Instance / (empty)
  ImU32 overflow_accent = 0; // +N overflow badge & hovered slot outline
};

[[nodiscard]] constexpr SearchTokenColors
resolveSearchTokenColors(bool is_light_theme) noexcept {
  if (is_light_theme) {
    return {
        .teleport = IM_COL32(120, 40, 160, 255),      // #7828A0 (CR >= 6.96)
        .unique_id = IM_COL32(26, 78, 184, 255),      // #1A4EB8 (CR >= 6.43)
        .action_id = IM_COL32(156, 82, 0, 255),       // #9C5200 (CR >= 5.02)
        .text_value = IM_COL32(110, 90, 0, 255),      // #6E5A00 (CR >= 5.81)
        .pickupable = IM_COL32(16, 114, 56, 255),     // #107238 (CR >= 5.21)
        .contained_in = IM_COL32(0, 110, 118, 255),   // #006E76 (CR >= 5.20)
        .creature_meta = IM_COL32(0, 98, 168, 255),   // #0062A8 (CR >= 5.48)
        .missing_ground = IM_COL32(178, 34, 34, 255), // #B22222 (CR >= 5.78)
        .meta_muted = IM_COL32(88, 92, 102, 255),     // #585C66 (CR >= 5.79)
        .overflow_accent = IM_COL32(0, 98, 168, 255), // #0062A8 (CR >= 5.48)
    };
  }
  return {
      .teleport = IM_COL32(208, 118, 236, 255),       // #D076EC (CR >= 5.47)
      .unique_id = IM_COL32(112, 164, 250, 255),      // #70A4FA (CR >= 6.13)
      .action_id = IM_COL32(255, 168, 36, 255),       // #FFA824 (CR >= 7.95)
      .text_value = IM_COL32(245, 210, 58, 255),      // #F5D23A (CR >= 10.36)
      .pickupable = IM_COL32(102, 216, 144, 255),     // #66D890 (CR >= 8.62)
      .contained_in = IM_COL32(84, 210, 212, 255),    // #54D2D4 (CR >= 8.44)
      .creature_meta = IM_COL32(88, 188, 245, 255),   // #58BCF5 (CR >= 7.26)
      .missing_ground = IM_COL32(255, 112, 102, 255), // #FF7066 (CR >= 5.68)
      .meta_muted = IM_COL32(156, 162, 172, 255),     // #9CA2AC (CR >= 5.98)
      .overflow_accent = IM_COL32(88, 188, 245, 255), // #58BCF5 (CR >= 7.26)
  };
}

[[nodiscard]] inline PaletteSlotColors
resolveSearchSlotColors(const SearchVisualContext &ctx) {
  if (ctx.slot_colors.wellNormal != 0 || ctx.slot_colors.outerShadow != 0) {
    return ctx.slot_colors;
  }
  return resolvePaletteSlotColors();
}

void drawStackCountBadge(ImDrawList *draw_list, ImVec2 slot_min,
                         ImVec2 slot_max, uint16_t count);

void drawMissingGroundBadge(ImDrawList *draw_list, ImVec2 min, ImVec2 max,
                            bool is_spawn_group);

void drawItemSpriteInSlot(ImDrawList *draw_list, ImVec2 slot_min,
                          ImVec2 slot_max, uint32_t item_id, uint16_t subtype,
                          const SearchVisualContext &ctx, bool hovered = false);

void drawCreatureSpriteInSlot(ImDrawList *draw_list, ImVec2 slot_min,
                              ImVec2 slot_max, std::string_view creature_name,
                              const Domain::Outfit &outfit, bool is_npc,
                              const SearchVisualContext &ctx,
                              bool hovered = false);

ContainerStripInteraction renderContainerContentStrip(
    ImDrawList *draw_list, ImVec2 origin, float available_width,
    std::span<const Domain::Search::ContainedItemSummary> items,
    const SearchVisualContext &ctx, bool allow_hover = true);

} // namespace MapEditor::UI::Widgets::Search
