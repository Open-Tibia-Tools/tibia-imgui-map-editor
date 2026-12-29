#include "DoodadPlacementPlanner.h"

#include "BrushUtils.h"
#include "Brushes/Behaviors/WeightedSelection.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/DoodadRedoBorderPlanner.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Utils/HashUtils.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace MapEditor::Brushes {

namespace {

int skipReasonPriority(DoodadBrush::PlacementSkipReason reason) noexcept {
  switch (reason) {
  case DoodadBrush::PlacementSkipReason::OutOfBounds:
    return 4;
  case DoodadBrush::PlacementSkipReason::BlockingTile:
    return 3;
  case DoodadBrush::PlacementSkipReason::DuplicateOwnItem:
    return 2;
  case DoodadBrush::PlacementSkipReason::OccupiedInPlan:
    return 1;
  }
  return 0;
}

uint32_t totalSingleChance(const DoodadAlternative &alternative) {
  return std::accumulate(alternative.getSingleItems().begin(),
                         alternative.getSingleItems().end(), 0u,
                         [](uint32_t sum, const SingleItem &item) {
                           return sum + item.chance;
                         });
}

uint32_t totalCompositeChance(const DoodadAlternative &alternative) {
  return std::accumulate(alternative.getComposites().begin(),
                         alternative.getComposites().end(), 0u,
                         [](uint32_t sum, const CompositeItem &item) {
                           return sum + item.chance;
                         });
}

Domain::Position absolutePosition(const Domain::Position &center,
                                  const Domain::Position &relative) {
  return {center.x + relative.x, center.y + relative.y,
          static_cast<int16_t>(center.z + relative.z)};
}

void appendLayoutTile(DoodadBrush::DoodadLayout &layout,
                      Services::Preview::PreviewTileData tile) {
  const auto existing = std::find_if(
      layout.begin(), layout.end(),
      [&tile](const Services::Preview::PreviewTileData &candidate) {
        return candidate.relativePosition == tile.relativePosition;
      });

  if (existing == layout.end()) {
    layout.push_back(std::move(tile));
    return;
  }

  existing->items.insert(existing->items.end(), tile.items.begin(),
                         tile.items.end());
  if (tile.composite_group_id != 0 && existing->composite_group_id == 0) {
    existing->composite_group_id = tile.composite_group_id;
  }
}

std::span<const std::pair<int, int>>
getAnchors(bool oneSize,
           const Services::BrushSettingsService *brushSettings) {
  static constexpr std::pair<int, int> kCenterOffset{0, 0};
  if (oneSize || !brushSettings) {
    return {&kCenterOffset, 1u};
  }
  const auto anchors = brushSettings->getCachedOffsets();
  return anchors.empty() ? std::span<const std::pair<int, int>>{&kCenterOffset, 1u}
                         : anchors;
}

DoodadBrush::DoodadLayout
buildSingleCandidate(const DoodadAlternative &alternative, std::mt19937 &rng,
                     int anchorX, int anchorY) {
  DoodadBrush::DoodadLayout candidate;
  const auto item = alternative.selectRandomSingle(rng);
  if (item.itemId == 0) {
    return candidate;
  }

  Services::Preview::PreviewTileData tile(anchorX, anchorY, 0);
  tile.composite_group_id = 0;
  tile.addItem(item.itemId, item.subtype.value_or(0), 0.0f, item.subtype);
  candidate.push_back(std::move(tile));
  return candidate;
}

DoodadBrush::DoodadLayout
buildCompositeCandidate(const DoodadAlternative &alternative, std::mt19937 &rng,
                        int anchorX, int anchorY, uint16_t groupId) {
  DoodadBrush::DoodadLayout candidate;
  const auto *composite = alternative.selectRandomComposite(rng);
  if (!composite) {
    return candidate;
  }

  for (const auto &offset : composite->tiles) {
    Services::Preview::PreviewTileData tile(anchorX + offset.dx,
                                            anchorY + offset.dy, offset.dz);
    tile.composite_group_id = groupId;
    for (const auto &item : offset.items) {
      if (item.itemId != 0) {
        tile.addItem(item.itemId, item.subtype.value_or(0), 0.0f, item.subtype);
      }
    }
    if (!tile.items.empty()) {
      appendLayoutTile(candidate, std::move(tile));
    }
  }

  return candidate;
}

DoodadBrush::DoodadLayout
buildRandomCandidate(const DoodadAlternative &alternative, std::mt19937 &rng,
                     uint32_t singleChance, uint32_t compositeChance,
                     int anchorX, int anchorY, uint16_t nextGroupId,
                     bool &usedComposite) {
  const auto totalChance = singleChance + compositeChance;
  if (totalChance == 0) {
    const size_t singleCount = alternative.getSingleItems().size();
    const size_t compCount = alternative.getComposites().size();
    const size_t totalItems = singleCount + compCount;
    if (totalItems == 0) {
      usedComposite = false;
      return {};
    }
    const size_t pick = WeightedSelection::randomRange(
        rng, 0, static_cast<uint32_t>(totalItems - 1));
    if (pick < singleCount) {
      usedComposite = false;
      const auto &item = alternative.getSingleItems()[pick];
      if (item.itemId == 0) return {};
      DoodadBrush::DoodadLayout candidate;
      Services::Preview::PreviewTileData tile(anchorX, anchorY, 0);
      tile.addItem(item.itemId, item.subtype.value_or(0), 0.0f, item.subtype);
      candidate.push_back(std::move(tile));
      return candidate;
    }
    usedComposite = true;
    DoodadBrush::DoodadLayout candidate;
    for (const auto &offset : alternative.getComposites()[pick - singleCount].tiles) {
      Services::Preview::PreviewTileData tile(anchorX + offset.dx,
                                              anchorY + offset.dy, offset.dz);
      tile.composite_group_id = nextGroupId;
      for (const auto &item : offset.items) {
        if (item.itemId != 0) {
          tile.addItem(item.itemId, item.subtype.value_or(0), 0.0f, item.subtype);
        }
      }
      if (!tile.items.empty()) {
        appendLayoutTile(candidate, std::move(tile));
      }
    }
    return candidate;
  }
  usedComposite =
      compositeChance > 0 &&
      (singleChance == 0 ||
       WeightedSelection::randomRange(rng, 1, totalChance) > singleChance);
  return usedComposite
             ? buildCompositeCandidate(alternative, rng, anchorX, anchorY,
                                       nextGroupId)
             : buildSingleCandidate(alternative, rng, anchorX, anchorY);
}

int calculateObjectCount(size_t area, const DoodadBrush &brush,
                         const Services::BrushSettingsService *brushSettings,
                         std::mt19937 &rng) {
  const size_t safeArea = std::max<size_t>(1, area);
  uint32_t objectRange = 0;

  if (brushSettings && brushSettings->getUseCustomThickness()) {
    const float customMod =
        std::clamp(brushSettings->getCustomThicknessMod(), 0.0f, 1.0f);
    objectRange = static_cast<uint32_t>(
        std::floor(static_cast<double>(safeArea) * customMod + 1e-4));
  } else if (const int32_t den = brush.getThicknessDenominator(); den > 0) {
    const int32_t num = std::max<int32_t>(0, brush.getThicknessNumerator());
    const int32_t safeDen = std::max<int32_t>(num, den);
    objectRange = static_cast<uint32_t>(
        (static_cast<uint64_t>(safeArea) * static_cast<uint64_t>(num)) /
        static_cast<uint64_t>(safeDen));
  } else {
    const float thickness = std::clamp(brush.getThickness(), 0.0f, 1.0f);
    objectRange = static_cast<uint32_t>(
        std::floor(static_cast<double>(safeArea) * thickness + 1e-4));
  }

  const uint32_t rolled = std::max<uint32_t>(
      1u, objectRange + WeightedSelection::randomRange(rng, 0, objectRange));
  return static_cast<int>(std::min<uint64_t>(safeArea, rolled));
}

template <typename Visitor>
void forEachExtraZeroChanceMultiAlt(const DoodadBrush &brush, Visitor &&visit) {
  const auto &alts = brush.getAlternatives();
  size_t posCount = 0;
  for (const auto &alt : alts) {
    for (const auto &s : alt.getSingleItems()) {
      if (s.chance > 0) ++posCount;
    }
    for (const auto &c : alt.getComposites()) {
      if (c.chance > 0) ++posCount;
    }
  }
  size_t flatIndex = posCount;
  size_t extraIndex = 0;
  for (const auto &alt : alts) {
    const bool multi = (alt.getSingleItems().size() + alt.getComposites().size()) > 1;
    for (const auto &s : alt.getSingleItems()) {
      if (s.chance == 0) {
        if (multi && !visit(extraIndex++, flatIndex)) return;
        ++flatIndex;
      }
    }
  }
  for (const auto &alt : alts) {
    const bool multi = (alt.getSingleItems().size() + alt.getComposites().size()) > 1;
    for (const auto &c : alt.getComposites()) {
      if (c.chance == 0) {
        if (multi && !visit(extraIndex++, flatIndex)) return;
        ++flatIndex;
      }
    }
  }
}

} // namespace

size_t DoodadPlacementPlanner::getScatterVariantCount(
    const DoodadBrush &brush) noexcept {
  const auto &alts = brush.getAlternatives();
  if (alts.empty()) {
    return 0;
  }
  if (alts.size() > 1) {
    size_t extraZeroChance = 0;
    forEachExtraZeroChanceMultiAlt(brush, [&](size_t, size_t) {
      ++extraZeroChance;
      return true;
    });
    return alts.size() + extraZeroChance;
  }
  const size_t total = brush.getTotalVariants();
  if (total <= 1) {
    return total;
  }
  size_t weightedCount = 0;
  for (const auto &s : alts[0].getSingleItems()) {
    if (s.chance > 0) ++weightedCount;
  }
  for (const auto &c : alts[0].getComposites()) {
    if (c.chance > 0) ++weightedCount;
  }
  return weightedCount >= 2 ? (total + 1) : total;
}

DoodadPlacementPlanner::ScatterVariantSelection
DoodadPlacementPlanner::resolveScatterVariant(const DoodadBrush &brush,
                                              size_t variation) noexcept {
  ScatterVariantSelection sel;
  const auto &alts = brush.getAlternatives();
  if (alts.empty()) {
    return sel;
  }
  if (alts.size() > 1) {
    const size_t count = getScatterVariantCount(brush);
    const size_t mode = count > 0 ? (variation % count) : 0;
    if (mode < alts.size()) {
      sel.altIndex = mode;
      return sel;
    }
    const size_t targetExtra = mode - alts.size();
    forEachExtraZeroChanceMultiAlt(brush, [&](size_t extraIdx, size_t flatIdx) {
      if (extraIdx == targetExtra) {
        sel.lockedVariantIndex = flatIdx;
        return false;
      }
      return true;
    });
    return sel;
  }
  const size_t total = brush.getTotalVariants();
  if (total > 1) {
    const size_t count = getScatterVariantCount(brush);
    const size_t mode = count > 0 ? (variation % count) : 0;
    if (count > total) {
      sel.lockedVariantIndex =
          (mode > 0) ? std::optional<size_t>(mode - 1) : std::nullopt;
    } else {
      sel.lockedVariantIndex = mode;
    }
  }
  return sel;
}

bool tileIsBlockingForDoodad(const Domain::Tile *tile) {
  if (!tile || (!tile->hasGround() && tile->getItemCount() == 0)) {
    return true;
  }
  return Types::tileHasBlockingContents(tile);
}

bool isNonDecoWallBrushItem(const BrushRegistry &registry, uint16_t serverId) {
  if (serverId == 0) {
    return false;
  }
  for (auto *brush : registry.getBrushesForItem(serverId)) {
    if (const auto *wb = asBrush<WallBrush>(brush);
        wb && wb->getType() != BrushType::WallDecoration) {
      return true;
    }
  }
  return false;
}

DoodadBrush::PlacementPlan DoodadPlacementPlanner::buildPlan(
    const Request &request) {
  const uint32_t seedVal =
      request.seed
          ? *request.seed
          : buildSeed(request.brush, request.center, request.brushSettings,
                      request.preferredVariation, request.forcePlace);
  const auto rawStamp =
      generateRawStamp(request.brush, request.brushSettings,
                       request.preferredVariation, seedVal);
  auto eval = evaluateRawStamp(request, rawStamp);

  DoodadBrush::PlacementPlan plan;
  for (size_t i = 0; i < eval.rawStamp.size(); ++i) {
    const auto &tile = eval.rawStamp[i];
    if (eval.tileSkips[i].has_value()) {
      plan.skipped.push_back({
          .position = absolutePosition(request.center, tile.relativePosition),
          .reason = *eval.tileSkips[i],
      });
    } else {
      plan.layout.push_back(tile);
    }
  }

  plan.redoTouches = buildRedoTouches(request, plan.layout);
  plan.affectedPositions =
      buildAffectedPositions(request, plan.layout, plan.redoTouches);
  return plan;
}

DoodadBrush::DoodadLayout
DoodadPlacementPlanner::generateRawStamp(
    const DoodadBrush &brush,
    const Services::BrushSettingsService *brushSettings,
    size_t preferredVariation,
    std::optional<uint32_t> seed) {
  std::mt19937 rng;
  if (seed) {
    rng.seed(*seed);
  } else {
    std::random_device rd;
    rng.seed(rd());
  }

  auto anchors = getAnchors(brush.isOneSize(), brushSettings);
  const auto scatterMode = !brush.isOneSize() && anchors.size() > 1;
  if (!scatterMode && brush.getTotalVariants() > 0) {
    const auto &[anchorX, anchorY] = anchors.front();
    return brush.buildVariantLayout(preferredVariation, anchorX, anchorY);
  }

  const auto scatterSel = resolveScatterVariant(brush, preferredVariation);
  const auto *alternative = brush.selectAlternative(scatterSel.altIndex);
  if (!alternative) {
    return {};
  }
  const std::optional<size_t> lockedVariantIndex = scatterSel.lockedVariantIndex;

  const auto singleChance = totalSingleChance(*alternative);
  const auto compositeChance = totalCompositeChance(*alternative);

  DoodadBrush::DoodadLayout rawStamp;
  std::unordered_set<Domain::Position> occupied;
  uint16_t nextGroupId = 1;

  auto tryCommitCandidate = [&](int anchorX, int anchorY) -> bool {
    bool usedComposite = false;
    auto candidate = lockedVariantIndex.has_value()
                         ? brush.buildVariantLayout(*lockedVariantIndex,
                                                    anchorX, anchorY)
                         : buildRandomCandidate(*alternative, rng, singleChance,
                                                compositeChance, anchorX,
                                                anchorY, nextGroupId,
                                                usedComposite);
    if (lockedVariantIndex.has_value()) {
      for (auto &tile : candidate) {
        if (tile.composite_group_id != 0) {
          tile.composite_group_id = nextGroupId;
          usedComposite = true;
        }
      }
    }
    if (candidate.empty()) {
      return false;
    }
    for (const auto &tile : candidate) {
      if (occupied.contains(tile.relativePosition)) {
        return false;
      }
    }
    for (auto &tile : candidate) {
      occupied.insert(tile.relativePosition);
      appendLayoutTile(rawStamp, std::move(tile));
    }
    if (usedComposite && nextGroupId < UINT16_MAX) {
      ++nextGroupId;
    }
    return true;
  };

  if (scatterMode) {
    const int objectCount =
        calculateObjectCount(anchors.size(), brush, brushSettings, rng);
    std::vector<std::pair<int, int>> shuffledAnchors(anchors.begin(),
                                                     anchors.end());
    // Portable Fisher-Yates shuffle guarantees O(N) full-density scatter.
    for (size_t i = shuffledAnchors.size(); i > 1; --i) {
      const auto j = WeightedSelection::randomRange(
          rng, 0, static_cast<uint32_t>(i - 1));
      std::swap(shuffledAnchors[i - 1], shuffledAnchors[j]);
    }
    int placedCount = 0;
    for (const auto &[anchorX, anchorY] : shuffledAnchors) {
      if (placedCount >= objectCount) {
        break;
      }
      if (tryCommitCandidate(anchorX, anchorY)) {
        ++placedCount;
      }
    }
  } else {
    for (const auto &[anchorX, anchorY] : anchors) {
      (void)tryCommitCandidate(anchorX, anchorY);
    }
  }
  return rawStamp;
}

DoodadBrush::DoodadLayout
DoodadPlacementPlanner::build(const Request &request) {
  return buildPlan(request).layout;
}

uint32_t DoodadPlacementPlanner::buildSeed(
    const DoodadBrush &brush, const Domain::Position &center,
    const Services::BrushSettingsService *brushSettings,
    size_t preferredVariation, bool forcePlace) {
  uint32_t seed = Utils::kFnvOffsetBasis;
  Utils::mixSeed(seed, brush.getName());
  Utils::mixSeed(seed, static_cast<uint32_t>(center.x));
  Utils::mixSeed(seed, static_cast<uint32_t>(center.y));
  Utils::mixSeed(seed, static_cast<uint32_t>(center.z));
  Utils::mixSeed(seed, forcePlace ? 1u : 0u);

  const auto anchors = getAnchors(brush.isOneSize(), brushSettings);
  Utils::mixSeed(seed, static_cast<uint32_t>(anchors.size()));
  for (const auto &[x, y] : anchors) {
    Utils::mixSeed(seed, static_cast<uint32_t>(x));
    Utils::mixSeed(seed, static_cast<uint32_t>(y));
  }

  return seed;
}

DoodadPlacementPlanner::RawStampEvaluation
DoodadPlacementPlanner::evaluateRawStamp(
    const Request &request, const DoodadBrush::DoodadLayout &rawStamp) {
  RawStampEvaluation eval;
  eval.rawStamp = rawStamp;
  eval.tileSkips.assign(rawStamp.size(), std::nullopt);

  // Pass 1: evaluate individual tile validity (bounds, blocking, duplicate).
  std::unordered_map<uint16_t, DoodadBrush::PlacementSkipReason> groupSkips;
  for (size_t i = 0; i < eval.rawStamp.size(); ++i) {
    const auto &tile = eval.rawStamp[i];
    const Domain::Position absPos =
        absolutePosition(request.center, tile.relativePosition);
    std::optional<DoodadBrush::PlacementSkipReason> reason;
    if (!isDoodadPositionInBounds(absPos, request.map)) {
      reason = DoodadBrush::PlacementSkipReason::OutOfBounds;
    } else if (request.map) {
      const auto *targetTile = request.map->getTile(absPos);
      if (!request.forcePlace && !request.brush.onBlocking_ &&
          tileIsBlockingForDoodad(targetTile)) {
        reason = DoodadBrush::PlacementSkipReason::BlockingTile;
      } else if (!request.forcePlace && !request.brush.onDuplicate_ &&
                 request.brush.tileHasOwnItem(targetTile)) {
        reason = DoodadBrush::PlacementSkipReason::DuplicateOwnItem;
      }
    }

    if (reason.has_value()) {
      eval.tileSkips[i] = *reason;
      const uint16_t groupId = tile.composite_group_id;
      if (groupId != 0) {
        auto [it, inserted] = groupSkips.emplace(groupId, *reason);
        if (!inserted &&
            skipReasonPriority(*reason) > skipReasonPriority(it->second)) {
          it->second = *reason;
        }
      }
    }
  }

  // Pass 2: propagate skip atomically across every tile in a failed composite.
  if (!groupSkips.empty()) {
    for (size_t i = 0; i < eval.rawStamp.size(); ++i) {
      const uint16_t groupId = eval.rawStamp[i].composite_group_id;
      if (groupId == 0) {
        continue;
      }
      if (const auto it = groupSkips.find(groupId); it != groupSkips.end()) {
        eval.tileSkips[i] = it->second;
      }
    }
  }

  // Pass 3: check OccupiedInPlan atomically per single or composite group.
  std::unordered_set<Domain::Position> occupiedAbs;
  std::unordered_map<uint16_t, std::vector<size_t>> compositeGroups;
  for (size_t i = 0; i < eval.rawStamp.size(); ++i) {
    if (eval.tileSkips[i].has_value()) {
      continue;
    }
    const uint16_t groupId = eval.rawStamp[i].composite_group_id;
    if (groupId == 0) {
      const Domain::Position absPos =
          absolutePosition(request.center, eval.rawStamp[i].relativePosition);
      if (!occupiedAbs.insert(absPos).second) {
        eval.tileSkips[i] = DoodadBrush::PlacementSkipReason::OccupiedInPlan;
      }
    } else {
      compositeGroups[groupId].push_back(i);
    }
  }

  for (size_t i = 0; i < eval.rawStamp.size(); ++i) {
    if (eval.tileSkips[i].has_value()) {
      continue;
    }
    const uint16_t groupId = eval.rawStamp[i].composite_group_id;
    if (groupId == 0) {
      continue;
    }
    auto it = compositeGroups.find(groupId);
    if (it == compositeGroups.end()) {
      continue;
    }
    const auto &indices = it->second;
    bool collision = false;
    for (const size_t idx : indices) {
      const Domain::Position absPos =
          absolutePosition(request.center, eval.rawStamp[idx].relativePosition);
      if (occupiedAbs.contains(absPos)) {
        collision = true;
        break;
      }
    }
    if (collision) {
      for (const size_t idx : indices) {
        eval.tileSkips[idx] = DoodadBrush::PlacementSkipReason::OccupiedInPlan;
      }
    } else {
      for (const size_t idx : indices) {
        occupiedAbs.insert(
            absolutePosition(request.center, eval.rawStamp[idx].relativePosition));
      }
    }
    compositeGroups.erase(it);
  }

  return eval;
}

std::vector<DoodadRedoBorderTouch> DoodadPlacementPlanner::buildRedoTouches(
    const Request &request, const DoodadBrush::DoodadLayout &layout) {
  if (!request.brush.redoBorders_) {
    return {};
  }

  std::vector<DoodadRedoBorderTouch> touches;
  std::unordered_map<Domain::Position, size_t> touchIndexes;
  const auto *clientData = request.clientData
                               ? request.clientData
                               : request.brush.registry_.getClientDataService();

  for (const auto &layoutTile : layout) {
    const auto absolute =
        absolutePosition(request.center, layoutTile.relativePosition);
    for (const auto &item : layoutTile.items) {
      if (item.itemId == 0) {
        continue;
      }

      const auto [it, inserted] =
          touchIndexes.emplace(absolute, touches.size());
      if (inserted) {
        touches.push_back({.position = absolute});
      }

      const uint16_t serverId = static_cast<uint16_t>(item.itemId);
      const Domain::ItemType *itemType =
          clientData ? clientData->getItemTypeByServerId(serverId) : nullptr;
      auto &touch = touches[it->second];
      if (itemType && itemType->isGround()) {
        touch.placedGround = true;
      } else if (isNonDecoWallBrushItem(request.brush.registry_, serverId)) {
        touch.placedWall = true;
      }
    }
  }

  return touches;
}

std::vector<Domain::Position> DoodadPlacementPlanner::buildAffectedPositions(
    const Request &request, const DoodadBrush::DoodadLayout &layout,
    const std::vector<DoodadRedoBorderTouch> &redoTouches) {
  std::vector<Domain::Position> positions;
  positions.reserve(layout.size() + redoTouches.size() * 9);

  for (const auto &layoutTile : layout) {
    const auto absPos =
        absolutePosition(request.center, layoutTile.relativePosition);
    if (isDoodadPositionInBounds(absPos, request.map)) {
      positions.push_back(absPos);
    }
  }

  for (const auto &position :
       buildDoodadRedoBorderPositions(redoTouches, request.map)) {
    positions.push_back(position);
  }

  return Utils::dedupeAndSortPositions(std::move(positions));
}

} // namespace MapEditor::Brushes
