#pragma once

#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/SelectionMode.h"
#include "Services/Map/Fill/BucketRegionCollector.h"
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace MapEditor::Services::Selection {

/**
 * Single axis-aligned silhouette contour edge segment in tile-local unscaled
 * world pixel coordinates relative to its tile origin.
 */
struct ContourSegment {
  float x0 = 0.0f;
  float y0 = 0.0f;
  float x1 = 0.0f;
  float y1 = 0.0f;
};

/**
 * Packed GL_R8 silhouette mask shared by Hover, Magic Wand, and Bucket Fill
 * previews.
 * Bit layout per texel:
 *   bit 0 (0x01): VISIBLE  (mask == 1)
 *   bit 1 (0x02): OCCLUDED (mask == 2)
 *   bit 2 (0x04): EDGE_TOP
 *   bit 3 (0x08): EDGE_BOT
 *   bit 4 (0x10): EDGE_LEFT
 *   bit 5 (0x20): EDGE_RIGHT
 */
struct UnifiedMaskData {
  static constexpr uint8_t kBitVisible = 0x01u;
  static constexpr uint8_t kBitOccluded = 0x02u;
  static constexpr uint8_t kBitEdgeTop = 0x04u;
  static constexpr uint8_t kBitEdgeBot = 0x08u;
  static constexpr uint8_t kBitEdgeLeft = 0x10u;
  static constexpr uint8_t kBitEdgeRight = 0x20u;
  static constexpr uint8_t kEdgeMask = 0x3Cu;

  Domain::Position origin{};
  int min_x = 0; // relative to origin in world pixels
  int min_y = 0;
  int width = 0;
  int height = 0;
  int step = 1;
  glm::vec2 min_local_px{0.0f, 0.0f};
  glm::vec2 max_local_px{0.0f, 0.0f};
  uint64_t revision = 0;
  std::vector<uint8_t> packed_r8;

  [[nodiscard]] bool isValid() const noexcept {
    return width > 0 && height > 0 && !packed_r8.empty();
  }
  void reset() noexcept {
    origin = {};
    min_x = 0;
    min_y = 0;
    width = 0;
    height = 0;
    step = 1;
    min_local_px = {0.0f, 0.0f};
    max_local_px = {0.0f, 0.0f};
    revision = 0;
    packed_r8.clear();
  }
  void clear() noexcept { reset(); }
  [[nodiscard]] uint8_t at(int x, int y) const noexcept {
    if (x < 0 || y < 0 || x >= width || y >= height) {
      return 0u;
    }
    return packed_r8[static_cast<size_t>(y) * static_cast<size_t>(width) +
                     static_cast<size_t>(x)];
  }
};

/**
 * Result of a non-mutating hover pick in Selection Mode.
 * rect_min_local_px / rect_max_local_px are in tile-local 32px world pixel
 * coordinates relative to entry.getPosition()'s tile origin (0, 0).
 */
struct HoverTargetInfo {
  Domain::Selection::SelectionEntry entry;
  glm::vec2 rect_min_local_px{0.0f, 0.0f};
  glm::vec2 rect_max_local_px{32.0f, 32.0f};
  std::vector<ContourSegment> contour_segments;
  std::vector<ContourSegment> hatch_segments;
  UnifiedMaskData mask;

  [[nodiscard]] bool isValid() const noexcept { return entry.isValid(); }
  void clear() noexcept {
    entry = Domain::Selection::SelectionEntry::invalid();
    rect_min_local_px = {0.0f, 0.0f};
    rect_max_local_px = {32.0f, 32.0f};
    contour_segments.clear();
    hatch_segments.clear();
    mask.clear();
  }
  [[nodiscard]] static HoverTargetInfo invalid() noexcept {
    return HoverTargetInfo{};
  }
};

/**
 * Pure CPU preview DTO for Ctrl+D Bucket Fill, sharing UnifiedMaskData with
 * Magic Wand.
 */
struct BucketPreviewData {
  bool valid = false;
  bool outside_selection_mask = false;
  bool use_sprite_silhouettes = false;
  Services::Map::Fill::BucketVisualKind visual_kind =
      Services::Map::Fill::BucketVisualKind::NormalFill;
  uint64_t revision = 0;
  Domain::Position origin{};
  std::string badge_text;
  uint32_t badge_accent_argb = 0xFF4AE8D8u;
  size_t total_matched_count = 0;
  bool viewport_clipped = false;
  UnifiedMaskData unified_mask;
  std::vector<ContourSegment> contour_segments;
  std::vector<ContourSegment> hatch_segments;
  std::vector<Domain::Position> fallback_tiles;
};

/**
 * Per-entity silhouette entry for Magic Wand previews.
 */
struct MagicWandEntitySilhouette {
  Domain::Position pos;
  glm::vec2 min_local_px{0.0f, 0.0f};
  glm::vec2 max_local_px{32.0f, 32.0f};
  std::vector<ContourSegment> contour_segments;
  std::vector<ContourSegment> hatch_segments;
};

/**
 * Pure CPU preview DTO for Tab-held Magic Wand live preview.
 */
struct MagicWandPreview {
  bool valid = false;
  bool additive = false;
  Domain::MagicWandMode mode = Domain::MagicWandMode::Viewport;
  bool use_sprite_silhouettes = false;
  uint64_t revision = 0;
  size_t floor_count = 0;
  Domain::Position origin;
  std::string target_label;
  std::vector<Domain::Selection::SelectionEntry> entries;
  std::vector<Domain::Position> tiles;
  std::vector<MagicWandEntitySilhouette> silhouettes;
  UnifiedMaskData unified_mask;
};

} // namespace MapEditor::Services::Selection
