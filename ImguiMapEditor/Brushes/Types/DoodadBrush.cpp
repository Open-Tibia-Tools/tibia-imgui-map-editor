#include "DoodadBrush.h"

#include "Brushes/Behaviors/WeightedSelection.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadPlacementPlanner.h"
#include "Brushes/Types/DoodadRedoBorderPlanner.h"
#include "Brushes/Types/DoodadTileApplier.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_set>
#include <utility>

namespace MapEditor::Brushes {

namespace {

template <typename Visitor>
void forEachFlattenedVariant(const std::vector<DoodadAlternative> &alternatives,
                             Visitor &&visit) {
  size_t index = 0;
  for (const auto &alt : alternatives) {
    for (const auto &s : alt.getSingleItems()) {
      if (s.chance > 0) {
        if (visit(index, &s, static_cast<const CompositeItem *>(nullptr))) return;
        ++index;
      }
    }
  }
  for (const auto &alt : alternatives) {
    for (const auto &c : alt.getComposites()) {
      if (c.chance > 0) {
        if (visit(index, static_cast<const SingleItem *>(nullptr), &c)) return;
        ++index;
      }
    }
  }
  for (const auto &alt : alternatives) {
    for (const auto &s : alt.getSingleItems()) {
      if (s.chance == 0) {
        if (visit(index, &s, static_cast<const CompositeItem *>(nullptr))) return;
        ++index;
      }
    }
  }
  for (const auto &alt : alternatives) {
    for (const auto &c : alt.getComposites()) {
      if (c.chance == 0) {
        if (visit(index, static_cast<const SingleItem *>(nullptr), &c)) return;
        ++index;
      }
    }
  }
}

} // namespace

DoodadBrush::DoodadBrush(std::string name, uint32_t lookId,
                         BrushRegistry &registry, bool draggable)
    : BrushBase(std::move(name), lookId, draggable), registry_(registry) {}

void DoodadBrush::setThickness(float value) {
  thickness_ = std::clamp(value, 0.0f, 1.0f);
  thicknessNumerator_ = static_cast<int32_t>(std::lround(thickness_ * 100.0f));
  thicknessDenominator_ = 100;
}

void DoodadBrush::setThicknessRatio(int32_t numerator, int32_t denominator) {
  if (denominator <= 0) {
    thicknessNumerator_ = 0;
    thicknessDenominator_ = 0;
    thickness_ = 0.0f;
    return;
  }
  thicknessNumerator_ = std::max<int32_t>(0, numerator);
  thicknessDenominator_ = std::max<int32_t>(thicknessNumerator_, denominator);
  thickness_ = static_cast<float>(thicknessNumerator_) /
               static_cast<float>(thicknessDenominator_);
}

size_t DoodadBrush::getTotalVariants() const noexcept {
  size_t total = 0;
  for (const auto &alt : alternatives_) {
    total += alt.getSingleItems().size() + alt.getComposites().size();
  }
  return total;
}

size_t DoodadBrush::getScatterVariantCount() const noexcept {
  return DoodadPlacementPlanner::getScatterVariantCount(*this);
}

DoodadBrush::DoodadLayout
DoodadBrush::buildVariantLayout(size_t variantIndex, int anchorX,
                                int anchorY) const {
  DoodadLayout layout;
  const size_t total = getTotalVariants();
  if (total == 0) {
    return layout;
  }

  const size_t targetIndex = variantIndex % total;
  forEachFlattenedVariant(
      alternatives_,
      [&](size_t index, const SingleItem *single,
          const CompositeItem *comp) -> bool {
        if (index != targetIndex) {
          return false;
        }
        if (single) {
          if (single->itemId != 0) {
            Services::Preview::PreviewTileData tile(anchorX, anchorY, 0);
            tile.composite_group_id = 0;
            tile.addItem(single->itemId, single->subtype.value_or(0), 0.0f,
                         single->subtype);
            layout.push_back(std::move(tile));
          }
          return true;
        }
        if (comp) {
          for (const auto &offset : comp->tiles) {
            Services::Preview::PreviewTileData tile(
                anchorX + offset.dx, anchorY + offset.dy, offset.dz);
            tile.composite_group_id = 1;
            for (const auto &item : offset.items) {
              if (item.itemId != 0) {
                tile.addItem(item.itemId, item.subtype.value_or(0), 0.0f,
                             item.subtype);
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
                existing->items.insert(existing->items.end(),
                                       tile.items.begin(), tile.items.end());
              }
            }
          }
          return true;
        }
        return false;
      });
  return layout;
}

std::optional<size_t>
DoodadBrush::selectWeightedVariantIndex(std::mt19937 &rng) const {
  std::vector<uint32_t> weights;
  weights.reserve(getTotalVariants());
  forEachFlattenedVariant(
      alternatives_,
      [&](size_t, const SingleItem *single,
          const CompositeItem *comp) -> bool {
        const uint32_t chance = single ? single->chance : (comp ? comp->chance : 0u);
        if (chance > 0) {
          weights.push_back(chance);
        }
        return false;
      });
  if (weights.empty()) {
    return std::nullopt;
  }
  return WeightedSelection::select(rng, weights);
}

std::optional<size_t>
DoodadBrush::findVariantIndexForItem(uint16_t serverId) const {
  if (serverId == 0) {
    return std::nullopt;
  }
  std::optional<size_t> found;
  forEachFlattenedVariant(
      alternatives_,
      [&](size_t index, const SingleItem *single,
          const CompositeItem *comp) -> bool {
        if (single && static_cast<uint16_t>(single->itemId) == serverId) {
          found = index;
          return true;
        }
        if (comp) {
          for (const auto &tile : comp->tiles) {
            for (const auto &item : tile.items) {
              if (static_cast<uint16_t>(item.itemId) == serverId) {
                found = index;
                return true;
              }
            }
          }
        }
        return false;
      });
  return found;
}

bool DoodadBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                       const DrawContext &ctx) {
  if (!tile) {
    return false;
  }

  const auto plan =
      buildPlacementPlan(tile->getPosition(), ctx.brushSettings,
                         static_cast<size_t>(ctx.variation), &map,
                         ctx.forcePlace);
  if (plan.layout.empty()) {
    return false;
  }

  return applyPlacementPlan(map, tile->getPosition(), plan, ctx);
}

bool DoodadBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  return undraw(map, tile, EraseOptions{}, true);
}

bool DoodadBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         const DrawContext &ctx) {
  const EraseOptions options{
      .matchingBrushOnly =
          ctx.brushSettings && ctx.brushSettings->getDoodadBrushEraseLike(),
      .preserveComplexItems =
          !ctx.brushSettings || ctx.brushSettings->getEraserLeaveUniqueItems(),
  };
  const bool autoBorder =
      !ctx.brushSettings || ctx.brushSettings->getAutoBorder();
  return undraw(map, tile, options, autoBorder);
}

bool DoodadBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         EraseOptions options, bool autoBorder) {
  return DoodadTileApplier(registry_).undrawTile(*this, map, tile, options,
                                                 autoBorder);
}

bool DoodadBrush::applyErasePlan(Domain::ChunkedMap &map, const ErasePlan &plan,
                                 EraseOptions options, bool autoBorder) const {
  return DoodadTileApplier(registry_).applyErasePlan(*this, map, plan, options,
                                                     autoBorder);
}

bool DoodadBrush::shouldEraseDoodadItem(const Domain::Item *item,
                                        EraseOptions options) const {
  return DoodadTileApplier(registry_).shouldEraseDoodadItem(*this, item,
                                                            options);
}

bool DoodadBrush::applyPlacementPlan(Domain::ChunkedMap &map,
                                     const Domain::Position &center,
                                     const PlacementPlan &plan,
                                     const DrawContext &ctx) const {
  return DoodadTileApplier(registry_).applyPlacementPlan(*this, map, center,
                                                         plan, ctx);
}

bool DoodadBrush::ownsItem(const Domain::Item *item) const {
  if (!item) {
    return false;
  }

  const auto brushId = registry_.getBrushId(this);
  if (const auto ownerBrushId = item->getOwnerBrushId();
      ownerBrushId != InvalidBrushId) {
    const IBrush *ownerBrush = registry_.getBrushById(ownerBrushId);
    if (!ownerBrush || ownerBrush->getType() != BrushType::Raw) {
      return brushId != InvalidBrushId && ownerBrushId == brushId;
    }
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
  if (lookId_ != 0 && lookId_ <= 0xFFFFu) {
    return static_cast<uint16_t>(lookId_);
  }
  for (const auto &alt : alternatives_) {
    for (const auto &single : alt.getSingleItems()) {
      if (single.itemId != 0 && single.itemId <= 0xFFFFu) {
        return static_cast<uint16_t>(single.itemId);
      }
    }
    for (const auto &comp : alt.getComposites()) {
      for (const auto &tile : comp.tiles) {
        for (const auto &entry : tile.items) {
          if (entry.itemId != 0 && entry.itemId <= 0xFFFFu) {
            return static_cast<uint16_t>(entry.itemId);
          }
        }
      }
    }
  }
  return 0;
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
  std::unordered_set<Domain::Position> uniquePositions;

  for (const auto &tile :
       buildPlacementLayout(center, brushSettings, preferredVariation, map,
                            forcePlace, seed)) {
    const Domain::Position absolutePosition(
        center.x + tile.relativePosition.x, center.y + tile.relativePosition.y,
        static_cast<int16_t>(center.z + tile.relativePosition.z));
    if (!uniquePositions.insert(absolutePosition).second) {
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
                            const Domain::ChunkedMap *map,
                            bool /*forcePlace*/,
                            std::optional<uint32_t> /*seed*/,
                            EraseOptions options) const {
  ErasePlan plan;
  if (!map) {
    return plan;
  }

  static constexpr std::pair<int, int> kCenterOffset{0, 0};
  std::span<const std::pair<int, int>> offsets{&kCenterOffset, 1u};
  if (!oneSize_ && brushSettings) {
    const auto cached = brushSettings->getCachedOffsets();
    if (!cached.empty()) {
      offsets = cached;
    }
  }

  std::vector<Domain::Position> positions;
  positions.reserve(offsets.size());
  for (const auto &[dx, dy] : offsets) {
    const Domain::Position absPos{center.x + dx, center.y + dy, center.z};
    if (isDoodadPositionInBounds(absPos, map)) {
      positions.push_back(absPos);
    }
  }

  // On a 1x1 or one_size footprint, union active composite variant offsets so
  // Ctrl+clicking a multi-tile/multi-floor composite erases its entire footprint.
  if (offsets.size() == 1 && getTotalVariants() > 0) {
    const auto variantLayout = buildVariantLayout(preferredVariation, 0, 0);
    for (const auto &tile : variantLayout) {
      if (tile.composite_group_id == 0) {
        continue;
      }
      const Domain::Position absPos{
          center.x + tile.relativePosition.x,
          center.y + tile.relativePosition.y,
          static_cast<int16_t>(center.z + tile.relativePosition.z)};
      if (isDoodadPositionInBounds(absPos, map)) {
        positions.push_back(absPos);
      }
    }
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
    bool needsRedo = redoBorders_;

    if (tile->getGround() &&
        shouldEraseDoodadItem(tile->getGround(), options)) {
      redoTouch.placedGround = true;
      removesAny = true;
      if (!needsRedo && DoodadTileApplier::itemOwnerNeedsRedoBorders(
                            registry_, tile->getGround())) {
        needsRedo = true;
      }
    }

    for (const auto &item : tile->getItems()) {
      if (!shouldEraseDoodadItem(item.get(), options)) {
        continue;
      }
      if (isNonDecoWallBrushItem(registry_,
                                 static_cast<uint16_t>(item->getServerId()))) {
        redoTouch.placedWall = true;
      }
      if (!needsRedo && DoodadTileApplier::itemOwnerNeedsRedoBorders(
                            registry_, item.get())) {
        needsRedo = true;
      }
      removesAny = true;
    }

    if (removesAny && needsRedo) {
      plan.redoTouches.push_back(redoTouch);
    }
  }

  plan.affectedPositions = plan.positions;
  for (const auto &position :
       buildDoodadRedoBorderPositions(plan.redoTouches, map)) {
    plan.affectedPositions.push_back(position);
  }
  plan.affectedPositions =
      Utils::dedupeAndSortPositions(std::move(plan.affectedPositions));
  return plan;
}

const DoodadAlternative *DoodadBrush::selectAlternative(size_t preferredIndex) const {
  if (alternatives_.empty()) {
    return nullptr;
  }
  if (preferredIndex < alternatives_.size()) {
    return &alternatives_[preferredIndex];
  }

  const auto index = WeightedSelection::randomRange(
      registry_.getRng(), 0, static_cast<uint32_t>(alternatives_.size() - 1));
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
