#pragma once

#include "Domain/Position.h"
#include "Presentation/Overlays/OuterAreaPerimeterRenderer.h"
#include "Presentation/Overlays/PreviewOverlayTileRenderer.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Services::Preview {
class ActiveStrokeDiffTracker;
} // namespace MapEditor::Services::Preview

namespace MapEditor::Presentation {

/**
 * Reusable hoisted cache for Modern-mode outset perimeter segments and LOD
 * area spans (hover zone/erase/outline/LOD + active brush stroke LOD & erase
 * cursor frame), with zero per-frame allocations after warmup.
 */
class PreviewModernPerimeterCache {
public:
  void clear() noexcept;

  void ensureHoverBuilt(
      std::span<const Services::Preview::PreviewTileData> tiles,
      const Domain::Position &anchorWorldPos, bool hasAnyZone,
      bool hasAnyEraseFootprint, bool needOutline, bool needLod);

  void ensureStrokeLodBuilt(
      const Services::Preview::ActiveStrokeDiffTracker &tracker);

  void ensureStrokeEraseFrameBuilt(
      std::span<const Services::Preview::PreviewTileData> tiles,
      const Domain::Position &anchorWorldPos, uint64_t previewRevision);

  [[nodiscard]] std::span<const PreviewModernZonePerimeterGroup>
  zoneGroups() const noexcept {
    return zone_groups_;
  }
  [[nodiscard]] std::span<const OutsetPerimeterSegment>
  eraseFootprintSegments() const noexcept {
    return erase_footprint_segments_;
  }
  [[nodiscard]] std::span<const OutsetPerimeterSegment>
  validOutlineSegments() const noexcept {
    return valid_outline_segments_;
  }
  [[nodiscard]] std::span<const OutsetPerimeterSegment>
  invalidOutlineSegments() const noexcept {
    return invalid_outline_segments_;
  }
  [[nodiscard]] std::span<const OutsetPerimeterSegment>
  lodPerimeterSegments() const noexcept {
    return lod_perimeter_segments_;
  }
  [[nodiscard]] std::span<const AreaTileSpan> lodAreaSpans() const noexcept {
    return lod_area_spans_;
  }

private:
  bool valid_ = false;
  bool built_outline_ = false;
  bool built_lod_ = false;
  bool stroke_lod_built_ = false;
  const Services::Preview::ActiveStrokeDiffTracker *stroke_lod_tracker_ =
      nullptr;
  uint64_t stroke_lod_revision_ = 0u;
  bool stroke_erase_built_ = false;
  Domain::Position stroke_erase_anchor_{};
  uint64_t stroke_erase_revision_ = 0u;
  size_t stroke_erase_tiles_size_ = 0u;

  std::vector<PreviewModernZonePerimeterGroup> zone_groups_;
  std::vector<OutsetPerimeterSegment> erase_footprint_segments_;
  std::vector<OutsetPerimeterSegment> valid_outline_segments_;
  std::vector<OutsetPerimeterSegment> invalid_outline_segments_;
  std::vector<OutsetPerimeterSegment> lod_perimeter_segments_;
  std::vector<AreaTileSpan> lod_area_spans_;

  std::vector<Domain::Position> scratch_positions_;
  std::vector<Domain::Position> scratch_sorted_;
  std::vector<OutsetPerimeterSegment> scratch_floor_edges_;
};

} // namespace MapEditor::Presentation
