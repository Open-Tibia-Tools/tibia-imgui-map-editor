#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
class DoodadBrush;
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Services::Replace {

/**
 * Extracts normalized XML probability weights for a set of target item IDs
 * belonging to a single weighted brush bucket (ground variants, border edge,
 * wall alignment, carpet edge, table alignment, or doodad single items).
 */
class BrushWeightExtractor {
public:
  BrushWeightExtractor() = delete;

  /**
   * Collect all single-tile weighted items across every alternative of a
   * DoodadBrush. Optionally reports whether any alternative contains
   * multi-tile composites.
   */
  [[nodiscard]] static std::vector<std::pair<uint16_t, uint32_t>>
  collectDoodadSingles(const Brushes::DoodadBrush &doodad,
                       bool *has_composites = nullptr);

  /**
   * Try extracting normalized Hamilton percentages aligned 1-to-1 with
   * `target_ids` from a single brush instance.
   */
  [[nodiscard]] static std::optional<std::vector<int32_t>>
  extractFromBrush(std::span<const uint16_t> target_ids,
                   const Brushes::IBrush &brush);

  /**
   * Search the brush registry for a weighted brush bucket containing every
   * item in `target_ids` and return their normalized XML weights aligned
   * 1-to-1 with `target_ids`.
   */
  [[nodiscard]] static std::optional<std::vector<int32_t>>
  extractForTargets(std::span<const uint16_t> target_ids,
                    const Brushes::BrushRegistry *brush_registry);
};

} // namespace MapEditor::Services::Replace
