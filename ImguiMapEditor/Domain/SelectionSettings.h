#pragma once
#include "SelectionMode.h"

namespace MapEditor::Domain {

/**
 * Stores current selection preferences.
 * Serialization is handled by Services::SettingsRegistry.
 *
 * Highlight visual styling (Classic vs Modern, accent color, pulse) lives in
 * Core::HighlightSettings on Services::AppSettings.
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

  /// Highlight entity under cursor in Selection mode (default ON).
  bool hover_highlight = true;

  /// Magic Wand scope: 0 = Viewport, 1 = Neighbour.
  int magic_wand_mode = 0;

  /// Constrain Magic Wand to the enclosing room (inside walls/doors), exempting WallBrush.
  bool magic_wand_constrain_to_room = false;

  /// Match visually similar items (color palette) in Magic Wand (default OFF).
  bool magic_wand_visual_similarity = false;

  /// Similarity threshold percentage (50..95, default 75) for Magic Wand visual matching.
  int magic_wand_visual_similarity_threshold = 75;

  /// When false (default), Tab (Magic Wand) and Ctrl+D (Bucket Fill) toggle ON/OFF.
  /// When true, Tab and Ctrl+D act as spring-loaded press-and-hold overrides.
  bool tool_shortcuts_press_to_hold = false;
};

} // namespace MapEditor::Domain
