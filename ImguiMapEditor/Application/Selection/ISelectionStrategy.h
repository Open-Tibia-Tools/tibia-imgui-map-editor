#pragma once
#include "Domain/FluidColorMap.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
struct SelectionSettings;
} // namespace Domain

namespace Services {
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace AppLogic {

using Services::Selection::ContourSegment;
using Services::Selection::HoverTargetInfo;

/**
 * Contextual parameters for selection picking and hover hit-testing.
 */
struct SelectionPickContext {
  const Services::ViewSettings *view_settings = nullptr;
  const Domain::SelectionSettings *selection_settings = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  int16_t current_floor = 7;
  float zoom = 1.0f;
  int64_t anim_time_ms = 0;
  int64_t anim_creature_ms = 0;
  bool allow_lazy_decode = true;
  bool build_hover_contour = false;
  bool build_hover_hatch = false;
  bool extract_cpu_segments = true;
  int search_range_override = 0;
  uint64_t map_mutation_epoch = 0;
  std::optional<Domain::FluidMapping> fluid_mapping;
};

/**
 * Interface for selection strategies.
 * Determines which entity to select when clicking or hovering on a tile.
 */
class ISelectionStrategy {
public:
  virtual ~ISelectionStrategy() = default;

  /**
   * Determine what to select at the given tile.
   * Returns SelectionEntry::invalid() when nothing selectable is hit.
   */
  [[nodiscard]] virtual Domain::Selection::SelectionEntry
  selectAt(const Domain::ChunkedMap *map, const Domain::Position &pos,
           const glm::vec2 &pixel_offset = {0.0f, 0.0f},
           const SelectionPickContext &ctx = {}) const = 0;

  /**
   * Non-blocking (0-I/O) hover hit-test returning the picked entity and its
   * tight tile-local pixel bounding box for optional hover highlight rendering.
   */
  [[nodiscard]] virtual HoverTargetInfo
  pickHoverTarget(const Domain::ChunkedMap *map, const Domain::Position &pos,
                  const glm::vec2 &pixel_offset = {0.0f, 0.0f},
                  const SelectionPickContext &ctx = {}) const {
    SelectionPickContext hover_ctx = ctx;
    hover_ctx.allow_lazy_decode = false;
    HoverTargetInfo info;
    info.entry = selectAt(map, pos, pixel_offset, hover_ctx);
    if (info.entry.isValid()) {
      info.rect_min_local_px = {0.0f, 0.0f};
      info.rect_max_local_px = {32.0f, 32.0f};
    }
    return info;
  }
};

} // namespace AppLogic
} // namespace MapEditor
