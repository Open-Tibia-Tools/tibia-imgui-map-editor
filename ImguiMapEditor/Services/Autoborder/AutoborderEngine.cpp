#include "AutoborderEngine.h"
#include "AutoborderExperimentalConfig.h"
#include "AutoborderFootprintOps.h"
#include "AutoborderResolvers.h"
#include "DualGridBorderPlanner.h"
#include "StructureBarrierFilter.h"

#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/BrushSettingsService.h"
#include "Utils/HashUtils.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <optional>
#include <random>
#include <span>
#include <type_traits>
#include <utility>

namespace MapEditor::Services::Autoborder {

namespace {

bool sameTileState(const Domain::Tile *lhs, const Domain::Tile *rhs) {
  if (lhs == rhs) {
    return true;
  }
  if (!lhs || !rhs) {
    return false;
  }
  return lhs->hasSameState(rhs);
}

uint32_t deterministicSeed(const PlacementIntent &intent) noexcept {
  uint32_t seed = Utils::kFnvOffsetBasis;
  if (intent.brush) {
    Utils::mixSeed(seed, intent.brush->getName());
    Utils::mixSeed(seed, static_cast<uint32_t>(intent.brush->getType()));
  }
  Utils::mixSeed(seed, static_cast<uint32_t>(intent.mode));
  Utils::mixSeed(seed, static_cast<uint32_t>(intent.context.variation));
  Utils::mixSeed(seed, intent.context.modifiers);
  Utils::mixSeed(seed, intent.context.specialAction ? 1u : 0u);
  Utils::mixSeed(seed, intent.context.forcePlace ? 1u : 0u);
  if (intent.seed != 0) {
    Utils::mixSeed(seed, intent.seed);
  }
  for (const auto &pos : intent.positions) {
    Utils::mixSeed(seed, static_cast<uint32_t>(pos.x));
    Utils::mixSeed(seed, static_cast<uint32_t>(pos.y));
    Utils::mixSeed(seed, static_cast<uint32_t>(pos.z));
  }
  return seed;
}

Domain::Position
computeCentroidAnchor(std::span<const Domain::Position> pts) noexcept {
  if (pts.empty()) {
    return {};
  }
  int64_t minX = pts.front().x;
  int64_t maxX = minX;
  int64_t minY = pts.front().y;
  int64_t maxY = minY;
  for (const auto &p : pts) {
    minX = std::min<int64_t>(minX, p.x);
    maxX = std::max<int64_t>(maxX, p.x);
    minY = std::min<int64_t>(minY, p.y);
    maxY = std::max<int64_t>(maxY, p.y);
  }
  return {static_cast<int32_t>(minX + (maxX - minX) / 2),
          static_cast<int32_t>(minY + (maxY - minY) / 2), pts.front().z};
}

void cloneTiles(Domain::ChunkedMap &scratchMap,
                const Domain::ChunkedMap &sourceMap,
                std::span<const Domain::Position> positions) {
  for (const auto &pos : positions) {
    if (const auto *tile = sourceMap.getTile(pos)) {
      scratchMap.setTile(pos, tile->clone());
    }
  }
}

const AutoborderExperimentalConfig *
resolveEffectiveExpCfg(const PlacementIntent &intent) noexcept {
  if (intent.experimentalConfig) {
    return intent.experimentalConfig;
  }
  if (intent.context.experimentalConfig) {
    return intent.context.experimentalConfig;
  }
  return intent.context.brushSettings
             ? &intent.context.brushSettings->getExperimentalAutoborder()
             : nullptr;
}

template <typename BrushT, typename DrawFn>
void applyPerTileIntent(Domain::ChunkedMap &scratchMap,
                        const Domain::ChunkedMap &sourceMap,
                        const PlacementIntent &intent, const BrushT *brush,
                        DrawFn &&drawFn,
                        std::vector<Domain::Position> *appliedOut = nullptr) {
  if (!brush) {
    return;
  }
  for (const auto &pos : intent.positions) {
    if (intent.mode == PlacementMode::Draw) {
      if (!brush->canDraw(sourceMap, pos)) {
        continue;
      }
      const bool existedBefore = (scratchMap.getTile(pos) != nullptr);
      if (auto *tile = scratchMap.getOrCreateTile(pos)) {
        if constexpr (std::is_same_v<
                          decltype(drawFn(*brush, *tile, intent.context)),
                          bool>) {
          if (drawFn(*brush, *tile, intent.context)) {
            if (appliedOut) {
              appliedOut->push_back(pos);
            }
          } else if (!existedBefore) {
            scratchMap.removeTile(pos);
          }
        } else {
          drawFn(*brush, *tile, intent.context);
          if (appliedOut) {
            appliedOut->push_back(pos);
          }
        }
      }
      continue;
    }
    if (auto *tile = getOrCloneTile(scratchMap, sourceMap, pos)) {
      brush->eraseFromTile(*tile);
      if (Domain::canPruneEmptyTile(sourceMap, *tile)) {
        scratchMap.removeTile(pos);
      }
    }
  }
}

TileDiffList buildTileDiffs(
    const Domain::ChunkedMap &beforeMap, const Domain::ChunkedMap &afterMap,
    std::span<const Domain::Position> affected,
    const std::vector<Domain::Position> *appliedFootprint = nullptr) {
  TileDiffList diffs;
  diffs.reserve(affected.size());
  for (const auto &pos : affected) {
    const auto *before = beforeMap.getTile(pos);
    const auto *after = afterMap.getTile(pos);
    if (sameTileState(before, after)) {
      const bool keepForPreview =
          appliedFootprint != nullptr && after != nullptr &&
          std::binary_search(appliedFootprint->begin(), appliedFootprint->end(),
                             pos);
      if (!keepForPreview) {
        continue;
      }
    }

    diffs.push_back(TileDiff{
        .position = pos,
        .after = after ? after->clone() : nullptr,
    });
  }
  return diffs;
}

std::optional<TileDiffList> tryPlanDualGridBorderArt(
    const Domain::ChunkedMap &map, const PlacementIntent &localIntent,
    const AutoborderExperimentalConfig *effectiveExpCfg, uint32_t featureSeed,
    bool includeUnchangedFootprint) {
  if (!effectiveExpCfg || !effectiveExpCfg->enable_border_art) {
    return std::nullopt;
  }

  if (const auto *groundBrush =
          dynamic_cast<const Brushes::GroundBrush *>(localIntent.brush)) {
    if (localIntent.mode == PlacementMode::Draw) {
      return planDualGridBorderArt(
          map, *groundBrush, localIntent.positions, *effectiveExpCfg,
          localIntent.context, featureSeed, includeUnchangedFootprint,
          localIntent.anchorPos);
    }
    if (localIntent.mode == PlacementMode::Erase) {
      return planDualGridBorderArtErase(
          map, *groundBrush, localIntent.positions,
          is25DCliffGroundBrush(*groundBrush));
    }
  }

  if (const auto *carpetBrush =
          dynamic_cast<const Brushes::CarpetBrush *>(localIntent.brush);
      carpetBrush && supportsDualGridCarpet(*carpetBrush)) {
    if (localIntent.mode == PlacementMode::Draw) {
      return planDualGridCarpetArt(
          map, *carpetBrush, localIntent.positions, *effectiveExpCfg,
          localIntent.context, featureSeed, includeUnchangedFootprint,
          localIntent.anchorPos);
    }
    if (localIntent.mode == PlacementMode::Erase) {
      return planDualGridCarpetArtErase(map, *carpetBrush,
                                        localIntent.positions);
    }
  }

  if (const auto *borderBrush =
          dynamic_cast<const Brushes::BorderBrush *>(localIntent.brush);
      borderBrush && supportsDualGridBorder(*borderBrush)) {
    if (localIntent.mode == PlacementMode::Draw) {
      return planDualGridBorderBrushArt(
          map, *borderBrush, localIntent.positions, *effectiveExpCfg,
          localIntent.context, featureSeed, includeUnchangedFootprint,
          localIntent.anchorPos);
    }
    if (localIntent.mode == PlacementMode::Erase) {
      return planDualGridBorderBrushArtErase(map, *borderBrush,
                                             localIntent.positions);
    }
  }

  return std::nullopt;
}

class RadiusOneResolver : public AutoborderResolver {
public:
  [[nodiscard]] std::vector<Domain::Position>
  expandAffectedPositions(const Domain::ChunkedMap & /*sourceMap*/,
                          const PlacementIntent &intent) const override {
    return expandByOne(intent.positions);
  }
};

class WallResolver final : public RadiusOneResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return intent.brush &&
           intent.brush->getType() == Brushes::BrushType::Wall;
  }

  void applyAndResolve(
      Domain::ChunkedMap &scratchMap, const Domain::ChunkedMap &sourceMap,
      const PlacementIntent &intent,
      const std::vector<Domain::Position> &affected,
      std::vector<Domain::Position> *appliedOut = nullptr) const override {
    const auto *wallBrush =
        dynamic_cast<const Brushes::WallBrush *>(intent.brush);
    applyPerTileIntent(
        scratchMap, sourceMap, intent, wallBrush,
        [](const auto &b, Domain::Tile &t, const auto &ctx) -> bool {
          return b.placeWallTile(t, ctx).changed;
        },
        appliedOut);

    if (!wallBrush ||
        (intent.mode == PlacementMode::Draw && intent.context.specialAction)) {
      return;
    }
    wallBrush->rebuildTiles(scratchMap, affected, intent.context.rng);
  }
};

class GroundResolver final : public RadiusOneResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return dynamic_cast<const Brushes::GroundBrush *>(intent.brush) != nullptr;
  }

  void applyAndResolve(
      Domain::ChunkedMap &scratchMap, const Domain::ChunkedMap &sourceMap,
      const PlacementIntent &intent,
      const std::vector<Domain::Position> &affected,
      std::vector<Domain::Position> *appliedOut = nullptr) const override {
    const auto *groundBrush =
        dynamic_cast<const Brushes::GroundBrush *>(intent.brush);
    applyPerTileIntent(
        scratchMap, sourceMap, intent, groundBrush,
        [](const auto &b, Domain::Tile &t, const auto &ctx) {
          return b.placeGroundTile(t, ctx);
        },
        appliedOut);

    if (!groundBrush) {
      return;
    }
    for (const auto &pos : affected) {
      rebuildGroundPreservingMetadata(scratchMap, sourceMap, pos, *groundBrush,
                                      intent.context);
    }
  }
};

} // namespace

AutoborderEngine::AutoborderEngine() {
  resolvers_.push_back(createWallDecorationResolver());
  resolvers_.push_back(std::make_unique<WallResolver>());
  resolvers_.push_back(std::make_unique<GroundResolver>());
  resolvers_.push_back(createCarpetResolver());
  resolvers_.push_back(createBorderResolver());
  resolvers_.push_back(createTableResolver());
  resolvers_.push_back(createOptionalBorderResolver());
  resolvers_.push_back(createEraserResolver());
}

AutoborderEngine::~AutoborderEngine() = default;

bool AutoborderEngine::canPlan(const PlacementIntent &intent) const {
  const bool isOptionalBorder =
      intent.brush &&
      intent.brush->getType() == Brushes::BrushType::OptionalBorder;
  const AutoborderExperimentalConfig *effectiveExpCfg =
      resolveEffectiveExpCfg(intent);
  const bool isDualGridBorderArt =
      effectiveExpCfg != nullptr && effectiveExpCfg->enable_border_art &&
      supportsDualGridBrush(intent.brush);
  if (!isOptionalBorder && !isDualGridBorderArt &&
      intent.context.brushSettings &&
      !intent.context.brushSettings->getAutoBorder()) {
    return false;
  }
  return intent.isValid() && findResolver(intent) != nullptr;
}

const AutoborderResolver *
AutoborderEngine::findResolver(const PlacementIntent &intent) const {
  for (const auto &resolver : resolvers_) {
    if (resolver->canResolve(intent)) {
      return resolver.get();
    }
  }
  return nullptr;
}

TileDiffList AutoborderEngine::plan(const Domain::ChunkedMap &map,
                                    const PlacementIntent &intent) const {
  return planInternal(map, intent, false);
}

TileDiffList AutoborderEngine::planPreview(const Domain::ChunkedMap &map,
                                           const PlacementIntent &intent) const {
  return planInternal(map, intent, true);
}

TileDiffList AutoborderEngine::planInternal(
    const Domain::ChunkedMap &map, const PlacementIntent &intent,
    bool includeUnchangedFootprint) const {
  const auto *resolver = findResolver(intent);
  if (!resolver) {
    return {};
  }

  PlacementIntent localIntent = intent;
  const AutoborderExperimentalConfig *effectiveExpCfg =
      resolveEffectiveExpCfg(intent);
  localIntent.experimentalConfig = effectiveExpCfg;
  localIntent.context.experimentalConfig = effectiveExpCfg;
  localIntent.context.activeStrokeBrush =
      intent.context.activeStrokeBrush ? intent.context.activeStrokeBrush
                                       : intent.brush;

  const auto brushType = localIntent.brush ? localIntent.brush->getType()
                                           : Brushes::BrushType::Raw;
  const bool supportsFeathering =
      localIntent.brush &&
      (brushType == Brushes::BrushType::Ground ||
       brushType == Brushes::BrushType::Carpet ||
       brushType == Brushes::BrushType::Border);
  const bool supportsStructureProtection = supportsFeathering;
  const auto *groundBrushPtr =
      dynamic_cast<const Brushes::GroundBrush *>(localIntent.brush);
  const auto *carpetBrushPtr =
      dynamic_cast<const Brushes::CarpetBrush *>(localIntent.brush);

  const uint32_t featureSeed =
      computeWorldStableFeatureSeed(localIntent.brush, localIntent.seed);
  localIntent.context.autoApplyOptionalBorder =
      localIntent.mode == PlacementMode::Draw && groundBrushPtr != nullptr &&
      localIntent.context.brushSettings != nullptr &&
      localIntent.context.brushSettings->getAutoBorder() &&
      localIntent.context.brushSettings->getAlwaysApplyOptionalBorder();
  if (localIntent.mode == PlacementMode::Draw && supportsStructureProtection &&
      localIntent.context.brushSettings != nullptr) {
    localIntent.context.protectWalls =
        localIntent.context.brushSettings->getProtectWalls();
    localIntent.context.protectMountains =
        localIntent.context.brushSettings->getProtectMountains();
  }
  const bool applyProtection =
      localIntent.mode == PlacementMode::Draw && supportsStructureProtection &&
      (localIntent.context.protectWalls ||
       localIntent.context.protectMountains);

  if (auto dualGrid = tryPlanDualGridBorderArt(
          map, localIntent, effectiveExpCfg, featureSeed,
          includeUnchangedFootprint)) {
    return std::move(*dualGrid);
  }

  const Domain::Position anchor =
      localIntent.anchorPos.value_or(computeCentroidAnchor(localIntent.positions));
  if (!localIntent.skipFeathering && localIntent.mode == PlacementMode::Draw &&
      supportsFeathering && effectiveExpCfg != nullptr &&
      effectiveExpCfg->enable_edge_feathering &&
      effectiveExpCfg->edge_feathering_strength > 0.0f) {
    localIntent.positions = applyOrganicFeathering(
        localIntent.positions, featureSeed,
        effectiveExpCfg->edge_feathering_strength,
        effectiveExpCfg->edge_feathering_scale);
    if (localIntent.positions.empty()) {
      return {};
    }
  }
  if (!localIntent.skipStructureFilter && applyProtection) {
    localIntent.positions = filterProtectedPositions(
        map, localIntent.brush, anchor, localIntent.positions,
        localIntent.context, localIntent.context.protectWalls,
        localIntent.context.protectMountains);
    if (localIntent.positions.empty()) {
      return {};
    }
  }

  const bool carpetStackMode =
      carpetBrushPtr != nullptr && resolveCarpetStackMode(localIntent);
  std::vector<Domain::Position> affected;
  if (carpetStackMode) {
    affected =
        computeCarpetStackAffected(map, localIntent, anchor, applyProtection);
  } else {
    affected = resolver->expandAffectedPositions(map, localIntent);
    if (applyProtection) {
      affected = filterProtectedAffectedPositions(
          map, localIntent.brush, anchor, affected, localIntent.context,
          localIntent.context.protectWalls,
          localIntent.context.protectMountains);
    }
  }
  if (affected.empty()) {
    return {};
  }

  const auto readPositions =
      resolver->expandReadPositions(localIntent, affected);
  Domain::ChunkedMap scratchMap;
  cloneTiles(scratchMap, map, readPositions);
  std::mt19937 localRng(deterministicSeed(localIntent));
  localIntent.context.rng = &localRng;

  if (includeUnchangedFootprint && localIntent.mode == PlacementMode::Draw) {
    std::vector<Domain::Position> appliedPositions;
    appliedPositions.reserve(localIntent.positions.size());
    resolver->applyAndResolve(scratchMap, map, localIntent, affected,
                              &appliedPositions);
    appliedPositions =
        Utils::dedupeAndSortPositions(std::move(appliedPositions));
    return buildTileDiffs(map, scratchMap, affected, &appliedPositions);
  }

  resolver->applyAndResolve(scratchMap, map, localIntent, affected);
  return buildTileDiffs(map, scratchMap, affected);
}

} // namespace MapEditor::Services::Autoborder
