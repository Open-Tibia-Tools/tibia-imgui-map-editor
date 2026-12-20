#pragma once
#include "SelectionMode.h"
#include <array>

namespace MapEditor::Domain {

/**
 * Stores current selection preferences.
 * Serialization is handled by Services::SettingsRegistry.
 */
struct SelectionSettings {
  /// Floor scope for selection operations
  SelectionFloorScope floor_scope = SelectionFloorScope::CurrentFloor;

  /// Whether to use pixel-perfect selection (sprite hit testing).
  /// When false, uses Smart selection (logical priority).
  bool use_pixel_perfect = false;

  /// Compensate diagonal floor offset when selecting across multiple floors.
  bool compensated = true;

  /// Selecting/deselecting a border-layer item also selects/deselects ground
  /// and all border-layer items on that tile.
  bool border_is_ground = true;

  /// Preserve destination contents instead of overwriting on drag-move.
  bool merge_move = false;

  /// Preserve destination contents instead of overwriting on paste.
  bool merge_paste = false;

  /// Automatically borderize affected tiles after drag-move (below threshold).
  bool borderize_drag = true;

  /// Maximum moved tile count that triggers automatic borderize-on-drag.
  int borderize_drag_threshold = 6000;

  /// Automatically borderize affected tiles after paste.
  bool borderize_paste = true;

  static constexpr std::array<float, 4> kDefaultHoverHighlightColor = {
      115.0f / 255.0f, 235.0f / 255.0f, 1.0f, 245.0f / 255.0f};

  /// Show subtle hover highlight in Selection Mode (default OFF).
  bool hover_highlight = false;

  /// RGBA color (0..1) for the Pixel-Perfect hover contour outline.
  std::array<float, 4> hover_highlight_color = kDefaultHoverHighlightColor;

  /// Fill visible Pixel-Perfect hover silhouette with 45-degree diagonal hatch (default OFF).
  bool hover_highlight_hatch = false;

  /// Opacity percentage (5..60) for diagonal hatch fill.
  int hover_highlight_hatch_opacity = 25;

  /// When true (default), hatch RGB tracks hover_highlight_color.
  bool hover_highlight_hatch_sync_color = true;

  /// Custom hatch RGB(A) used when hover_highlight_hatch_sync_color is false.
  std::array<float, 4> hover_highlight_hatch_color = kDefaultHoverHighlightColor;

  /// Magic Wand scope: 0 = Viewport, 1 = Neighbour.
  int magic_wand_mode = 0;

  /// Constrain Magic Wand to the enclosing room (inside walls/doors), exempting WallBrush.
  bool magic_wand_constrain_to_room = false;

  /// Match visually similar items (color palette) in Magic Wand (default OFF).
  bool magic_wand_visual_similarity = false;

  /// Similarity threshold percentage (50..95, default 75) for Magic Wand visual matching.
  int magic_wand_visual_similarity_threshold = 75;
};

} // namespace MapEditor::Domain
