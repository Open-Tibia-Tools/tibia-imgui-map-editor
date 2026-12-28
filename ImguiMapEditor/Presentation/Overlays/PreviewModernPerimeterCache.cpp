#include "Presentation/Overlays/PreviewModernPerimeterCache.h"

#include "Core/Config.h"
#include "Presentation/Overlays/GridSpanEdgeUtils.h"
#include "Services/Preview/ActiveStrokeDiffTracker.h"
#include <algorithm>

namespace MapEditor::Presentation {

namespace {

[[nodiscard]] constexpr bool isValidFloor(int wz) noexcept {
  return wz >= Config::Map::MIN_FLOOR && wz <= Config::Map::MAX_FLOOR;
}

template <typename Pred>
void collectFilteredWorldPositions(
    std::span<const Services::Preview::PreviewTileData> tiles,
    const Domain::Position &anchor, Pred &&pred,
    std::vector<Domain::Position> &out) {
  out.clear();
  for (const auto &t : tiles) {
    if (!pred(t)) continue;
    const int wz =
        static_cast<int>(anchor.z) + static_cast<int>(t.relativePosition.z);
    if (!isValidFloor(wz)) continue;
    out.push_back(Domain::Position{anchor.x + t.relativePosition.x,
                                   anchor.y + t.relativePosition.y,
                                   static_cast<int16_t>(wz)});
  }
}

} // namespace

void PreviewModernPerimeterCache::clear() noexcept {
  valid_ = built_outline_ = built_lod_ = false;
  stroke_lod_built_ = stroke_erase_built_ = false;
  stroke_lod_tracker_ = nullptr;
  stroke_lod_revision_ = stroke_erase_revision_ = 0u;
  stroke_erase_tiles_size_ = 0u;
  stroke_erase_anchor_ = {};
  for (auto &g : zone_groups_) g.segments.clear();
  zone_groups_.clear();
  erase_footprint_segments_.clear();
  valid_outline_segments_.clear();
  invalid_outline_segments_.clear();
  lod_perimeter_segments_.clear();
  lod_area_spans_.clear();
  scratch_floor_edges_.clear();
}

void PreviewModernPerimeterCache::ensureHoverBuilt(
    std::span<const Services::Preview::PreviewTileData> tiles,
    const Domain::Position &anchorWorldPos, bool hasAnyZone,
    bool hasAnyEraseFootprint, bool needOutline, bool needLod) {
  if (valid_ && (!needOutline || built_outline_) && (!needLod || built_lod_)) {
    return;
  }
  stroke_lod_built_ = stroke_erase_built_ = false;

  auto extractFiltered = [&](auto &&pred,
                             std::vector<OutsetPerimeterSegment> &out) {
    out.clear();
    collectFilteredWorldPositions(tiles, anchorWorldPos, pred,
                                  scratch_positions_);
    if (!scratch_positions_.empty()) {
      extractTileSetOutsetPerimeter(scratch_positions_, out, scratch_sorted_,
                                    &scratch_floor_edges_);
    }
  };

  if (!valid_) {
    zone_groups_.clear();
    erase_footprint_segments_.clear();
    if (hasAnyZone) {
      for (const auto &t : tiles) {
        if (t.zone_color == 0u || t.is_erase_footprint) continue;
        const bool exists = std::any_of(
            zone_groups_.begin(), zone_groups_.end(),
            [&t](const PreviewModernZonePerimeterGroup &g) noexcept {
              return g.zoneColor == t.zone_color && g.isInvalid == t.is_invalid;
            });
        if (!exists) {
          zone_groups_.push_back(
              PreviewModernZonePerimeterGroup{t.zone_color, t.is_invalid, {}});
        }
      }
      for (auto &g : zone_groups_) {
        extractFiltered(
            [&g](const auto &t) noexcept {
              return !t.is_erase_footprint && t.zone_color == g.zoneColor &&
                     t.is_invalid == g.isInvalid;
            },
            g.segments);
      }
    }
    if (hasAnyEraseFootprint) {
      extractFiltered(
          [](const auto &t) noexcept { return t.is_erase_footprint; },
          erase_footprint_segments_);
    }
    valid_ = true;
  }

  if (needOutline && !built_outline_) {
    extractFiltered([](const auto &t) noexcept { return !t.is_invalid; },
                    valid_outline_segments_);
    extractFiltered([](const auto &t) noexcept { return t.is_invalid; },
                    invalid_outline_segments_);
    built_outline_ = true;
  }

  if (needLod && !built_lod_) {
    lod_area_spans_.clear();
    const bool anyPrimary = std::any_of(
        tiles.begin(), tiles.end(),
        [](const auto &t) noexcept { return t.is_primary_footprint; });
    extractFiltered(
        [anyPrimary](const auto &t) noexcept {
          return !anyPrimary || t.is_primary_footprint;
        },
        lod_perimeter_segments_);
    if (!scratch_positions_.empty()) {
      buildCoalescedAreaSpans(scratch_positions_, lod_area_spans_);
    }
    built_lod_ = true;
  }
}

void PreviewModernPerimeterCache::ensureStrokeLodBuilt(
    const Services::Preview::ActiveStrokeDiffTracker &tracker) {
  valid_ = built_outline_ = built_lod_ = false;
  if (stroke_lod_built_ && stroke_lod_tracker_ == &tracker &&
      stroke_lod_revision_ == tracker.getRevision()) {
    return;
  }
  lod_perimeter_segments_.clear();
  lod_area_spans_.clear();
  scratch_positions_.clear();
  scratch_positions_.reserve(tracker.tileCount());
  for (const auto &st : tracker.getTiles()) {
    scratch_positions_.push_back(st.pos);
  }
  if (!scratch_positions_.empty()) {
    extractTileSetOutsetPerimeter(scratch_positions_, lod_perimeter_segments_,
                                  scratch_sorted_, &scratch_floor_edges_);
    buildCoalescedAreaSpans(scratch_positions_, lod_area_spans_);
  }
  stroke_lod_built_ = true;
  stroke_lod_tracker_ = &tracker;
  stroke_lod_revision_ = tracker.getRevision();
}

void PreviewModernPerimeterCache::ensureStrokeEraseFrameBuilt(
    std::span<const Services::Preview::PreviewTileData> tiles,
    const Domain::Position &anchorWorldPos, uint64_t previewRevision) {
  valid_ = built_outline_ = built_lod_ = false;
  if (stroke_erase_built_ && stroke_erase_anchor_ == anchorWorldPos &&
      stroke_erase_revision_ == previewRevision &&
      stroke_erase_tiles_size_ == tiles.size()) {
    return;
  }
  erase_footprint_segments_.clear();
  collectFilteredWorldPositions(
      tiles, anchorWorldPos,
      [](const auto &t) noexcept { return t.is_erase_footprint; },
      scratch_positions_);
  if (!scratch_positions_.empty()) {
    extractTileSetOutsetPerimeter(scratch_positions_, erase_footprint_segments_,
                                  scratch_sorted_, &scratch_floor_edges_);
  }
  stroke_erase_built_ = true;
  stroke_erase_anchor_ = anchorWorldPos;
  stroke_erase_revision_ = previewRevision;
  stroke_erase_tiles_size_ = tiles.size();
}

} // namespace MapEditor::Presentation
