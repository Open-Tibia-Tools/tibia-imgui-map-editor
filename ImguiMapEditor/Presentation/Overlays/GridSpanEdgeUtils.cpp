#include "Presentation/Overlays/GridSpanEdgeUtils.h"

#include <algorithm>
#include <tuple>

namespace MapEditor::Presentation {

void appendMergedAreaSpan(std::vector<AreaTileSpan> &spans, int16_t z,
                          int32_t y, int32_t x0, int32_t x1) {
  if (!spans.empty()) {
    auto &back = spans.back();
    if (back.z == z && back.y == y && x0 <= back.x1 + 1) {
      back.x1 = std::max(back.x1, x1);
      return;
    }
  }
  spans.push_back({z, y, x0, x1});
}

void mergeAreaTileSpans(std::vector<AreaTileSpan> &spans) {
  if (spans.size() <= 1u) {
    return;
  }
  std::sort(spans.begin(), spans.end(),
            [](const AreaTileSpan &a, const AreaTileSpan &b) noexcept {
              if (a.z != b.z) return a.z > b.z;
              if (a.y != b.y) return a.y < b.y;
              return a.x0 < b.x0;
            });
  size_t w = 0u;
  for (const auto &cur : spans) {
    if (w > 0u) {
      auto &prev = spans[w - 1u];
      if (prev.z == cur.z && prev.y == cur.y && cur.x0 <= prev.x1 + 1) {
        prev.x1 = std::max(prev.x1, cur.x1);
        continue;
      }
    }
    spans[w++] = cur;
  }
  spans.resize(w);
}

void buildCoalescedAreaSpans(std::vector<Domain::Position> &positions,
                             std::vector<AreaTileSpan> &out_spans) {
  out_spans.clear();
  if (positions.empty()) {
    return;
  }
  std::sort(positions.begin(), positions.end(),
            [](const Domain::Position &a, const Domain::Position &b) noexcept {
              return std::tie(b.z, a.y, a.x) < std::tie(a.z, b.y, b.x);
            });
  for (const auto &p : positions) {
    appendMergedAreaSpan(out_spans, p.z, p.y, p.x, p.x);
  }
}

void mergeCollinearEdges(std::vector<PreviewEdgeSegment> &edges) {
  if (edges.size() <= 1u) {
    return;
  }
  std::sort(edges.begin(), edges.end(),
            [](const PreviewEdgeSegment &a,
               const PreviewEdgeSegment &b) noexcept {
              const bool ah = (a.y0 == a.y1);
              const bool bh = (b.y0 == b.y1);
              if (ah != bh) return ah > bh;
              const auto aOrd =
                  ah ? std::tie(a.y0, a.x0) : std::tie(a.x0, a.y0);
              const auto bOrd =
                  bh ? std::tie(b.y0, b.x0) : std::tie(b.x0, b.y0);
              return std::tie(a.z, a.zone_color, a.is_invalid, aOrd) <
                     std::tie(b.z, b.zone_color, b.is_invalid, bOrd);
            });
  size_t w = 0u;
  for (const auto &cur : edges) {
    if (w > 0u) {
      auto &prev = edges[w - 1u];
      const bool ph = (prev.y0 == prev.y1);
      const bool ch = (cur.y0 == cur.y1);
      if (ph == ch && prev.z == cur.z && prev.zone_color == cur.zone_color &&
          prev.is_invalid == cur.is_invalid) {
        if (ph && prev.y0 == cur.y0 && prev.x1 == cur.x0) {
          prev.x1 = cur.x1;
          continue;
        }
        if (!ph && prev.x0 == cur.x0 && prev.y1 == cur.y0) {
          prev.y1 = cur.y1;
          continue;
        }
      }
    }
    edges[w++] = cur;
  }
  edges.resize(w);
}

void mergeCollinearOutsetSegments(std::vector<OutsetPerimeterSegment> &edges) {
  if (edges.size() <= 1u) {
    return;
  }
  std::sort(edges.begin(), edges.end(),
            [](const OutsetPerimeterSegment &a,
               const OutsetPerimeterSegment &b) noexcept {
              if (a.ny != b.ny) return a.ny < b.ny;
              if (a.nx != b.nx) return a.nx < b.nx;
              if (a.ny != 0) {
                return (a.y0 != b.y0) ? (a.y0 < b.y0) : (a.x0 < b.x0);
              }
              return (a.x0 != b.x0) ? (a.x0 < b.x0) : (a.y0 < b.y0);
            });

  size_t write = 0u;
  for (const auto &cur : edges) {
    if (write > 0u) {
      auto &prev = edges[write - 1u];
      if (prev.nx == cur.nx && prev.ny == cur.ny) {
        if (prev.ny != 0 && prev.y0 == cur.y0 && prev.x1 >= cur.x0) {
          prev.x1 = std::max(prev.x1, cur.x1);
          continue;
        }
        if (prev.ny == 0 && prev.x0 == cur.x0 && prev.y1 >= cur.y0) {
          prev.y1 = std::max(prev.y1, cur.y1);
          continue;
        }
      }
    }
    edges[write++] = cur;
  }
  edges.resize(write);
}

} // namespace MapEditor::Presentation
