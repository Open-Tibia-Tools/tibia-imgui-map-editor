#include "DoodadBrush.h"

#include "BrushUtils.h"
#include "Brushes/Behaviors/WeightedSelection.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadPlacementPlanner.h"
#include "Brushes/Types/DoodadRedoBorderPlanner.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <cstdint>
#include <unordered_set>

namespace MapEditor::Brushes {

DoodadBrush::DoodadBrush(std::string name, uint32_t lookId,
                         BrushRegistry &registry, bool draggable)
    : BrushBase(std::move(name), lookId, draggable), registry_(registry) {}

size_t DoodadBrush::getTotalVariants() const noexcept {
  if (alternatives_.size() > 1) {
    return alternatives_.size();
  }
  if (alternatives_.size() == 1) {
    const auto &alt = alternatives_.front();
    return alt.getSingleItems().size() + alt.getComposites().size();
  }
  return 0;
}

DoodadBrush::DoodadLayout
DoodadBrush::buildVariantLayout(size_t variantIndex, int anchorX,
                                int anchorY) const {
  DoodadLayout layout;
  if (alternatives_.size() != 1) {
    return layout;
  }
  const auto &alt = alternatives_.front();
  const auto &singles = alt.getSingleItems();
  const auto &composites = alt.getComposites();
  const size_t total = singles.size() + composites.size();
  if (total == 0) {
    return layout;
  }

  auto buildSingleLayout = [&](const SingleItem &s) {
    if (s.itemId != 0) {
      Services::Preview::PreviewTileData tile(anchorX, anchorY, 0);
      tile.addItem(s.itemId, static_cast<uint16_t>(s.subtype));
      layout.push_back(std::move(tile));
    }
    return layout;
  };

  auto buildCompositeLayout = [&](const CompositeItem &comp) {
    for (const auto &offset : comp.tiles) {
      Services::Preview::PreviewTileData tile(anchorX + offset.dx,
                                              anchorY + offset.dy, offset.dz);
      for (const auto &item : offset.items) {
        if (item.itemId != 0) {
          tile.addItem(item.itemId, static_cast<uint16_t>(item.subtype));
        }
      }
      if (!tile.items.empty()) {
        auto existing = std::find_if(
            layout.begin(), layout.end(),
            [&tile](const Services::Preview::PreviewTileData &c) {
              return c.relativePosition == tile.relativePosition;
            });
        if (existing == layout.end()) {
          layout.push_back(std::move(tile));
        } else {
          existing->items.insert(existing->items.end(), tile.items.begin(),
                                 tile.items.end());
        }
      }
    }
    return layout;
  };

  size_t remaining = variantIndex % total;
  // Order positive-chance entries first, followed by zero-chance entries,
  // so default variant 0 never picks a chance="0" item when a positive one exists.
  for (const auto &s : singles) {
    if (s.chance > 0) {
      if (remaining == 0) return buildSingleLayout(s);
      --remaining;
    }
  }
  for (const auto &comp : composites) {
    if (comp.chance > 0) {
      if (remaining == 0) return buildCompositeLayout(comp);
      --remaining;
    }
  }
  for (const auto &s : singles) {
    if (s.chance == 0) {
      if (remaining == 0) return buildSingleLayout(s);
      --remaining;
    }
  }
  for (const auto &comp : composites) {
    if (comp.chance == 0) {
      if (remaining == 0) return buildCompositeLayout(comp);
      --remaining;
    }
  }
  return layout;
}

void DoodadBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                       const DrawContext &ctx) {
  if (!tile) {
    return;
  }

  const auto plan =
      buildPlacementPlan(tile->getPosition(), ctx.brushSettings,
                         static_cast<size_t>(ctx.variation), &map,
                         ctx.forcePlace);
  if (plan.layout.empty()) {
    return;
  }

  applyPlacementPlan(map, tile->getPosition(), plan, ctx);
}

bool DoodadBrush::ownsItem(const Domain::Item *item) const {
  if (!item) {
    return false;
  }

  const auto brushId = registry_.getBrushId(this);
  if (const auto ownerBrushId = item->getOwnerBrushId();
      ownerBrushId != InvalidBrushId) {
    return brushId != InvalidBrushId && ownerBrushId == brushId;
  }

  return ownedItemIds_.contains(static_cast<uint16_t>(item->getServerId()));
}

void DoodadBrush::collectOwnedItemIds(std::vector<uint16_t> &out) const {
  const size_t start = out.size();
  out.reserve(start + ownedItemIds_.size());
  for (const uint16_t itemId : ownedItemIds_) {
    if (itemId != 0) out.push_back(itemId);
  }
  std::sort(
      out.begin() + static_cast<std::vector<uint16_t>::difference_type>(start),
      out.end());
}

void DoodadBrush::addAlternative(DoodadAlternative alternative) {
  for (const auto &single : alternative.getSingleItems()) {
    ownedItemIds_.insert(static_cast<uint16_t>(single.itemId));
    registry_.registerItemBinding(static_cast<uint16_t>(single.itemId), this);
    if (lookId_ == 0) {
      lookId_ = single.itemId;
    }
  }

  for (const auto &composite : alternative.getComposites()) {
    for (const auto &tile : composite.tiles) {
      for (const auto &item : tile.items) {
        ownedItemIds_.insert(static_cast<uint16_t>(item.itemId));
        registry_.registerItemBinding(static_cast<uint16_t>(item.itemId), this);
        if (lookId_ == 0) {
          lookId_ = item.itemId;
        }
      }
    }
  }

  alternatives_.push_back(std::move(alternative));
}

uint16_t DoodadBrush::getPreviewItemId() const {
  return static_cast<uint16_t>(lookId_);
}

DoodadBrush::DoodadLayout
DoodadBrush::buildPreviewTiles(const Domain::Position &anchor,
                               const Services::BrushSettingsService *brushSettings,
                               const Domain::ChunkedMap *map,
                               std::optional<uint32_t> seed,
                               bool forcePlace) const {
  return buildPlacementLayout(anchor, brushSettings, activeVariation_, map,
                              forcePlace, seed);
}

DoodadBrush::DoodadLayout
DoodadBrush::buildPlacementLayout(const Domain::Position &center,
                                  const Services::BrushSettingsService *brushSettings,
                                  size_t preferredVariation,
                                  const Domain::ChunkedMap *map,
                                  bool forcePlace,
                                  std::optional<uint32_t> seed) const {
  return buildPlacementPlan(center, brushSettings, preferredVariation, map,
                            forcePlace, seed)
      .layout;
}

DoodadBrush::PlacementPlan
DoodadBrush::buildPlacementPlan(const Domain::Position &center,
                                const Services::BrushSettingsService *brushSettings,
                                size_t preferredVariation,
                                const Domain::ChunkedMap *map,
                                bool forcePlace,
                                std::optional<uint32_t> seed) const {
  return DoodadPlacementPlanner::buildPlan(
      {.brush = *this,
       .center = center,
       .brushSettings = brushSettings,
       .preferredVariation = preferredVariation,
       .map = map,
       .forcePlace = forcePlace,
       .seed = seed});
}

std::vector<Domain::Position>
DoodadBrush::getPlacementPositions(const Domain::Position &center,
                                   const Services::BrushSettingsService *brushSettings,
                                   size_t preferredVariation,
                                   const Domain::ChunkedMap *map,
                                   bool forcePlace,
                                   std::optional<uint32_t> seed) const {
  std::vector<Domain::Position> positions;
  std::unordered_set<int64_t> uniquePositions;

  for (const auto &tile :
       buildPlacementLayout(center, brushSettings, preferredVariation, map,
                            forcePlace, seed)) {
    const Domain::Position absolutePosition(
        center.x + tile.relativePosition.x, center.y + tile.relativePosition.y,
        static_cast<int16_t>(center.z + tile.relativePosition.z));
    if (!uniquePositions.insert(encodeDoodadPosition(absolutePosition)).second) {
      continue;
    }

    positions.push_back(absolutePosition);
  }

  return positions;
}

DoodadBrush::ErasePlan
DoodadBrush::buildErasePlan(const Domain::Position &center,
                            const Services::BrushSettingsService *brushSettings,
                            size_t preferredVariation,
                            const Domain::ChunkedMap *map, bool forcePlace,
                            std::optional<uint32_t> seed,
                            EraseOptions options) const {
  ErasePlan plan;
  if (!map) {
    return plan;
  }

  auto rawLayout = DoodadPlacementPlanner::generateRawStamp(
      *this, brushSettings, preferredVariation, seed);
  std::vector<Domain::Position> positions;
  positions.reserve(rawLayout.size());
  for (const auto &tile : rawLayout) {
    positions.push_back({
        center.x + tile.relativePosition.x,
        center.y + tile.relativePosition.y,
        static_cast<int16_t>(center.z + tile.relativePosition.z)
    });
  }
  if (positions.empty()) {
    positions.push_back(center);
  }
  positions = Utils::dedupeAndSortPositions(std::move(positions));

  plan.positions = positions;

  for (const auto &position : positions) {
    const auto *tile = map->getTile(position);
    if (!tile) {
      continue;
    }

    DoodadRedoBorderTouch redoTouch{.position = position};
    bool removesAny = false;

    auto groundOptions = options;
    groundOptions.preserveComplexItems = false;
    if (tile->getGround() &&
        shouldEraseDoodadItem(tile->getGround(), groundOptions)) {
      redoTouch.placedGround = true;
      removesAny = true;
    }

    for (const auto &item : tile->getItems()) {
      if (!shouldEraseDoodadItem(item.get(), options)) {
        continue;
      }
      if (const auto *itemType = item->getType();
          itemType && itemType->isWall()) {
        redoTouch.placedWall = true;
      }
      removesAny = true;
    }

    if (removesAny && redoBorders_) {
      plan.redoTouches.push_back(redoTouch);
    }
  }

  plan.affectedPositions = plan.positions;
  if (redoBorders_) {
    for (const auto &position :
         buildDoodadRedoBorderPositions(plan.redoTouches)) {
      plan.affectedPositions.push_back(position);
    }
  }
  plan.affectedPositions = Utils::dedupeAndSortPositions(std::move(plan.affectedPositions));
  return plan;
}

const DoodadAlternative *DoodadBrush::selectAlternative(size_t preferredIndex) const {
  if (alternatives_.empty()) {
    return nullptr;
  }
  if (preferredIndex < alternatives_.size()) {
    return &alternatives_[preferredIndex];
  }

  const auto index =
      WeightedSelection::randomRange(registry_.getRng(), 0, static_cast<uint32_t>(alternatives_.size() - 1));
  return &alternatives_[index];
}

bool DoodadBrush::tileHasOwnItem(const Domain::Tile *tile) const {
  if (!tile) {
    return false;
  }
  if (tile->getGround() && ownsItem(tile->getGround())) {
    return true;
  }
  for (const auto &item : tile->getItems()) {
    if (item && ownsItem(item.get())) {
      return true;
    }
  }
  return false;
}

} // namespace MapEditor::Brushes
