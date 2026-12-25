#pragma once

#include <cstddef>
#include <cstdint>

#include <imgui.h>

#include "Domain/Search/SearchTypes.h"
#include "Services/Search/SearchResultProjector.h"
#include "UI/Widgets/Search/SearchSlotBadges.h"

namespace MapEditor::UI::Widgets::Search {

inline constexpr float kGroupHeaderHeight = 38.0f;
inline constexpr float kNormalChildHeight = 44.0f;
inline constexpr float kContainerChildHeight = 74.0f;
inline constexpr float kChildIndent = 20.0f;
inline constexpr float kCardSpacing = 4.0f;
inline constexpr float kCardPadding = 4.0f;
inline constexpr float kCardIconSize = 32.0f;

/**
 * Mouse interaction snapshot returned by every search result card renderer.
 * Allows SearchResultsPanel to coordinate expand/collapse, map jump, keyboard
 * selection focus, and right-click context menus cleanly.
 */
struct CardInteraction {
  bool clicked = false;
  bool double_clicked = false;
  bool right_clicked = false;
  bool hovered = false;
};

/**
 * Rendering specification for a collapsible search result group header (38px).
 */
struct GroupHeaderSpec {
  ImVec2 row_min{};
  ImVec2 row_max{};
  const Domain::Search::SearchResultGroup *group = nullptr;
  size_t display_index = 1;
  size_t match_count = 0;
  bool expanded = false;
  bool selected = false;
  int id = 0;
};

/**
 * Rendering specification for a normal (44px) or container (74px) child card.
 */
struct ChildCardSpec {
  ImVec2 row_min{};
  ImVec2 row_max{};
  const Domain::Search::SearchResultGroup *group = nullptr;
  const Domain::Search::SearchResultEntry *entry = nullptr;
  size_t display_index = 1;
  size_t total_entries = 1;
  float indent = kChildIndent;
  bool selected = false;
  int id = 0;
};

/**
 * Computes font-aware row heights for SearchResultProjector.
 * Returns exact Redux heights (38/44/74 px) at standard font sizes (12-15pt)
 * and expands gently at larger global Verdana sizes (up to 20pt) so stacked
 * lines never overlap.
 */
[[nodiscard]] Services::Search::RowHeights computeSearchRowHeights();

/**
 * Renders a GroupHeader card inside [spec.row_min, spec.row_max]:
 * crisp vector chevron, #idx, 32x32 sprite/badge, group title, and
 * right-aligned "(N match|matches)".
 */
[[nodiscard]] CardInteraction
renderGroupHeader(ImDrawList *draw_list, const GroupHeaderSpec &spec,
                  const SearchVisualContext &ctx);

/**
 * Renders a NormalChild card (indented by spec.indent, default 20px):
 * #idx, sunken 32x32 sprite/badge, colored attribute tokens on Line 1,
 * and muted "Position: [x, y, z]" on Line 2.
 */
[[nodiscard]] CardInteraction
renderNormalChild(ImDrawList *draw_list, const ChildCardSpec &spec,
                  const SearchVisualContext &ctx);

/**
 * Renders a ContainerChild card (indented by spec.indent, default 20px):
 * left #idx + vertically centered sunken 32x32 container sprite; right side
 * top container contents strip + bottom attribute tokens and Position line.
 */
[[nodiscard]] CardInteraction
renderContainerChild(ImDrawList *draw_list, const ChildCardSpec &spec,
                     const SearchVisualContext &ctx);

} // namespace MapEditor::UI::Widgets::Search
