#include "WallPushPullPreviewProvider.h"

#include "Domain/Item.h"
#include "Domain/Tile.h"
#include <algorithm>

namespace MapEditor::Services::Preview {

namespace {
constexpr uint32_t kPlacedWashArgb = 0x3544DDAAu;
constexpr uint32_t kRemovedWashArgb = 0x40FF5544u;
} // namespace

void WallPushPullPreviewProvider::setPlan(const Map::WallPushPullPlan &plan) {
  active_ = plan.valid;
  anchor_ = plan.origin;
  tiles_.clear();
  bounds_ = PreviewBounds{};

  if (!plan.valid || plan.diffs.empty()) {
    if (++contentRevision_ == 0u) {
      contentRevision_ = 1u;
    }
    return;
  }

  std::vector<Domain::Position> placedSorted = plan.placedPositions;
  std::sort(placedSorted.begin(), placedSorted.end());
  std::vector<Domain::Position> removedSorted = plan.removedPositions;
  std::sort(removedSorted.begin(), removedSorted.end());

  tiles_.reserve(plan.diffs.size());
  for (const auto &diff : plan.diffs) {
    const bool isPlaced = std::binary_search(
        placedSorted.begin(), placedSorted.end(), diff.position);
    const bool isRemoved =
        !isPlaced && std::binary_search(removedSorted.begin(),
                                        removedSorted.end(), diff.position);
    PreviewTileData pt(diff.position.x - anchor_.x,
                       diff.position.y - anchor_.y,
                       diff.position.z - anchor_.z);
    pt.is_primary_footprint = isPlaced || isRemoved;
    const PreviewItemRole stackRole =
        isPlaced ? PreviewItemRole::Primary
                 : (isRemoved ? PreviewItemRole::Surviving
                              : PreviewItemRole::AutoBorderDelta);
    if (diff.after) {
      if (const auto *g = diff.after->getGround()) {
        pt.addItem(g->getServerId(), g->getCount(), 0.0f, std::nullopt,
                   PreviewItemRole::ContextExisting);
      }
      for (const auto &item : diff.after->getItems()) {
        if (item) {
          pt.addItem(item->getServerId(), item->getCount(), 0.0f, std::nullopt,
                     stackRole);
        }
      }
    }
    pt.replace_map_hooks = true;
    if (isPlaced) {
      pt.zone_color = kPlacedWashArgb;
    } else if (isRemoved) {
      pt.zone_color = kRemovedWashArgb;
    }
    if (!pt.empty()) {
      bounds_.expand(pt.relativePosition);
      tiles_.push_back(std::move(pt));
    }
  }

  if (++contentRevision_ == 0u) {
    contentRevision_ = 1u;
  }
}

} // namespace MapEditor::Services::Preview
