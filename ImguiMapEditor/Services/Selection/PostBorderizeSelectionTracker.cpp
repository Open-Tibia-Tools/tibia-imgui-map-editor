#include "PostBorderizeSelectionTracker.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/Selection/SelectionEntityOps.h"
#include "Services/Selection/SelectionService.h"
#include <algorithm>

namespace MapEditor::Services::Selection {

namespace {

[[nodiscard]] bool isNonRawOwnerId(
    Core::BrushId ownerId,
    const ::MapEditor::Brushes::BrushRegistry *registry) noexcept {
  if (ownerId == Core::InvalidBrushId || !registry) {
    return false;
  }
  const auto *owner = registry->getBrushById(ownerId);
  return owner != nullptr &&
         owner->getType() != ::MapEditor::Brushes::BrushType::Raw;
}

[[nodiscard]] bool isTrackedBorderItemWithKind(
    const Domain::Item *item,
    const ::MapEditor::Brushes::BrushRegistry *registry,
    TrackedAlignedKind alignedKind) {
  if (!item) {
    return false;
  }
  if (registry) {
    if (::MapEditor::Brushes::Helpers::isItemGroundBorder(item, *registry)) {
      return true;
    }
    if (::MapEditor::Brushes::Helpers::isItemAnyCarpet(item, *registry)) {
      return false;
    }
    if (alignedKind != TrackedAlignedKind::None) {
      return false;
    }
    if (::MapEditor::Brushes::Helpers::resolveNonRawOwner(item, *registry) !=
        nullptr) {
      return false;
    }
  }
  return SelectionEntityOps::isBorderLayerItem(
      item, registry ? registry->getClientDataService() : nullptr);
}

[[nodiscard]] TrackedAlignedKind resolveTrackedAlignedKind(
    const Domain::Item *item,
    const ::MapEditor::Brushes::BrushRegistry *registry) {
  if (!item || !registry) {
    return TrackedAlignedKind::None;
  }
  if (const auto *owner =
          ::MapEditor::Brushes::Helpers::resolveNonRawOwner(item, *registry)) {
    switch (owner->getType()) {
    case ::MapEditor::Brushes::BrushType::Wall:
    case ::MapEditor::Brushes::BrushType::WallDecoration:
      return TrackedAlignedKind::Wall;
    case ::MapEditor::Brushes::BrushType::Carpet:
      return TrackedAlignedKind::Carpet;
    case ::MapEditor::Brushes::BrushType::Table:
      return TrackedAlignedKind::Table;
    default:
      return TrackedAlignedKind::None;
    }
  }
  if (::MapEditor::Brushes::Helpers::resolveAlignedBrushForItem(
          item, *registry, ::MapEditor::Brushes::BrushType::Wall) != nullptr) {
    return TrackedAlignedKind::Wall;
  }
  if (::MapEditor::Brushes::Helpers::resolveAlignedBrushForItem(
          item, *registry, ::MapEditor::Brushes::BrushType::Carpet) !=
      nullptr) {
    return TrackedAlignedKind::Carpet;
  }
  if (::MapEditor::Brushes::Helpers::resolveAlignedBrushForItem(
          item, *registry, ::MapEditor::Brushes::BrushType::Table) != nullptr) {
    return TrackedAlignedKind::Table;
  }
  return TrackedAlignedKind::None;
}

} // namespace

void recordTrackedItem(TrackedTileItems &tracked, const Domain::Item *item,
                       const ::MapEditor::Brushes::BrushRegistry *registry) {
  if (!item) {
    return;
  }
  const uint16_t sid = static_cast<uint16_t>(item->getServerId());
  const TrackedAlignedKind alignedKind =
      resolveTrackedAlignedKind(item, registry);
  if (isTrackedBorderItemWithKind(item, registry, alignedKind)) {
    ++tracked.border_counts[sid];
    return;
  }
  tracked.non_borders.push_back(TrackedItemRef{
      .ptr = item,
      .server_id = sid,
      .owner_brush_id = item->getOwnerBrushId(),
      .aligned_kind = alignedKind,
  });
}

void reselectTrackedTileItems(
    const Domain::Position &pos, const Domain::Tile &tile,
    TrackedTileItems &tracked, SelectionService &selection,
    const ::MapEditor::Brushes::BrushRegistry *registry) {
  if (tracked.non_borders.empty() && tracked.border_counts.empty()) {
    return;
  }
  const auto &items = tile.getItems();
  for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
    const Domain::Item *item = items[idx].get();
    if (!item) {
      continue;
    }
    const uint16_t sid = static_cast<uint16_t>(item->getServerId());
    const TrackedAlignedKind currentKind =
        resolveTrackedAlignedKind(item, registry);
    const bool isBorder =
        isTrackedBorderItemWithKind(item, registry, currentKind);
    auto match = std::find_if(
        tracked.non_borders.begin(), tracked.non_borders.end(),
        [item, sid, isBorder, currentKind, registry](const TrackedItemRef &ref) {
          if (ref.ptr != item) {
            return false;
          }
          if (ref.server_id == sid) {
            return true;
          }
          if (isBorder) {
            return false;
          }
          if (ref.owner_brush_id != Core::InvalidBrushId &&
              (!registry || isNonRawOwnerId(ref.owner_brush_id, registry))) {
            return item->getOwnerBrushId() == ref.owner_brush_id;
          }
          return ref.aligned_kind != TrackedAlignedKind::None &&
                 currentKind == ref.aligned_kind;
        });
    if (match != tracked.non_borders.end()) {
      selection.addEntity(
          Domain::Selection::SelectionEntry::forItem(pos, idx, sid));
      tracked.non_borders.erase(match);
      continue;
    }
    if (auto it = tracked.border_counts.find(sid);
        it != tracked.border_counts.end() && it->second > 0) {
      selection.addEntity(
          Domain::Selection::SelectionEntry::forItem(pos, idx, sid));
      --it->second;
    }
  }
}

} // namespace MapEditor::Services::Selection
