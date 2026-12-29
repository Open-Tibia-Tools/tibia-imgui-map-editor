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
  std::vector<::MapEditor::Brushes::WallPushPullPreviewTile> previewTiles;
  previewTiles.reserve(plan.diffs.size());
  for (const auto &diff : plan.diffs) {
    previewTiles.push_back(
        {.position = diff.position, .after = diff.after.get()});
  }
  setSnapshot({
      .valid = plan.valid,
      .origin = plan.origin,
      .placedPositions = plan.placedPositions,
      .removedPositions = plan.removedPositions,
      .tiles = previewTiles,
  });
}

void WallPushPullPreviewProvider::setSnapshot(
    const ::MapEditor::Brushes::WallPushPullPreviewSnapshot &snapshot) {
  active_ = snapshot.valid;
  anchor_ = snapshot.origin;
  tiles_.clear();
  bounds_ = PreviewBounds{};

  if (!snapshot.valid || snapshot.tiles.empty()) {
    if (++contentRevision_ == 0u) {
      contentRevision_ = 1u;
    }
    return;
  }

  std::vector<Domain::Position> placedSorted(snapshot.placedPositions.begin(),
                                             snapshot.placedPositions.end());
  std::sort(placedSorted.begin(), placedSorted.end());
  std::vector<Domain::Position> removedSorted(snapshot.removedPositions.begin(),
                                              snapshot.removedPositions.end());
  std::sort(removedSorted.begin(), removedSorted.end());

  tiles_.reserve(snapshot.tiles.size());
  for (const auto &diff : snapshot.tiles) {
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
