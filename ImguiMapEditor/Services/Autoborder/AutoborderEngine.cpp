#include "AutoborderEngine.h"
#include "AutoborderResolvers.h"
#include "AutoborderScratch.h"
#include "DualGridBorderPlanner.h"
#include "StructureBarrierFilter.h"

#include "Brushes/AutoborderFootprintOps.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/AutoborderExperimentalConfig.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBorderUpdater.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/FlatHashMap.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/BrushSettingsService.h"
#include "Utils/HashUtils.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <random>
#include <span>
#include <utility>

namespace MapEditor::Services::Autoborder {

namespace {

struct ScratchMapCleanGuard {
  AutoborderScratch &scratch;
  ~ScratchMapCleanGuard() noexcept { scratch.clearScratchMap(); }
};

bool sameTileState(const Domain::Tile *lhs, const Domain::Tile *rhs) {
  if (lhs == rhs) return true;
  if (!lhs || !rhs) return false;
  return lhs->hasSameState(rhs);
}

Domain::Position
computeCentroidAnchor(std::span<const Domain::Position> pts) noexcept {
  if (pts.empty()) return {};
  int64_t minX = pts.front().x, maxX = minX;
  int64_t minY = pts.front().y, maxY = minY;
  for (const auto &p : pts) {
    minX = std::min<int64_t>(minX, p.x);
    maxX = std::max<int64_t>(maxX, p.x);
    minY = std::min<int64_t>(minY, p.y);
    maxY = std::max<int64_t>(maxY, p.y);
  }
  return {static_cast<int32_t>(minX + (maxX - minX) / 2),
          static_cast<int32_t>(minY + (maxY - minY) / 2), pts.front().z};
}

const ::MapEditor::Brushes::AutoborderExperimentalConfig *
resolveEffectiveExpCfg(const PlacementIntent &intent) noexcept {
  if (intent.experimentalConfig) return intent.experimentalConfig;
  if (intent.context.experimentalConfig) return intent.context.experimentalConfig;
  return intent.context.brushSettings
             ? &intent.context.brushSettings->getExperimentalAutoborder()
             : nullptr;
}

uint16_t selectWeightedGroundItemWorldSeeded(
    const std::vector<std::pair<uint16_t, uint32_t>> &items,
    uint64_t totalWeight, uint16_t firstNonZeroId, uint32_t baseSeed,
    const Domain::Position &pos) noexcept {
  if (totalWeight == 0u) return 0u;
  if (items.size() == 1u) return firstNonZeroId;
  const uint64_t h =
      Core::splitMix64(AutoborderEngine::makeWorldTileSeed(baseSeed, pos));
  const uint64_t roll = h % totalWeight;
  uint64_t cumulative = 0u;
  for (const auto &[id, chance] : items) {
    if (chance == 0u) continue;
    cumulative += static_cast<uint64_t>(chance);
    if (roll < cumulative) return id;
  }
  return firstNonZeroId;
}

bool placeGroundTileWorldSeeded(Domain::Tile &tile,
                                const Brushes::GroundBrush &brush,
                                const Brushes::DrawContext &ctx,
                                uint64_t totalWeight, uint16_t firstNonZeroId,
                                uint32_t baseSeed,
                                const Domain::Position &pos) {
  if (totalWeight == 0u) return false;
  if (ctx.brushRegistry &&
      Brushes::Types::shouldSkipAltGroundPlacement(ctx.brushRegistry, tile,
                                                   ctx)) {
    return false;
  }
  const uint16_t itemId = selectWeightedGroundItemWorldSeeded(
      brush.getGroundItems(), totalWeight, firstNonZeroId, baseSeed, pos);
  if (itemId == 0u) return false;
  uint16_t placementItemId = itemId;
  if (ctx.brushRegistry) {
    if (const auto *metadata =
            ctx.brushRegistry->getBorderItemMetadata(itemId);
        metadata && metadata->groundEquivalent != 0u) {
      placementItemId = metadata->groundEquivalent;
    }
  }
  auto groundItem = Brushes::Types::createTypedItem(ctx, placementItemId);
  tile.setGround(std::move(groundItem));
  tile.setGroundBrushId(ctx.ownerBrushId);
  return true;
}

void buildTileDiffsMoveOut(
    const Domain::ChunkedMap &beforeMap, Domain::ChunkedMap &afterMap,
    std::span<const Domain::Position> affected,
    const std::vector<Domain::Position> *appliedFootprint,
    TileDiffList &outDiffs) {
  outDiffs.clear();
  outDiffs.reserve(affected.size());
  for (const auto &pos : affected) {
    const auto *before = beforeMap.getTile(pos);
    const auto *after = afterMap.getTile(pos);
    if (sameTileState(before, after)) {
      const bool keepForPreview =
          appliedFootprint != nullptr && after != nullptr &&
          std::binary_search(appliedFootprint->begin(), appliedFootprint->end(),
                             pos);
      if (!keepForPreview) continue;
    }
    outDiffs.push_back(TileDiff{
        .position = pos,
        .after = after ? afterMap.removeTile(pos) : nullptr,
    });
  }
}

std::optional<TileDiffList> tryPlanDualGridBorderArt(
    const Domain::ChunkedMap &map, const PlacementIntent &intent,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig *cfg, uint32_t featureSeed,
    bool includeUnchanged) {
  if (!cfg || !cfg->enable_border_art) return std::nullopt;
  const bool isDraw = (intent.mode == PlacementMode::Draw);
  const bool isErase = (intent.mode == PlacementMode::Erase);

  if (const auto *gb = Brushes::asBrush<Brushes::GroundBrush>(intent.brush)) {
    if (isDraw) {
      return planDualGridBorderArt(map, *gb, intent.positions, *cfg,
                                   intent.context, featureSeed,
                                   includeUnchanged, intent.anchorPos);
    }
    if (isErase) {
      return planDualGridBorderArtErase(map, *gb, intent.positions,
                                        is25DCliffGroundBrush(*gb));
    }
  }
  if (const auto *cb = Brushes::asBrush<Brushes::CarpetBrush>(intent.brush);
      cb && supportsDualGridCarpet(*cb)) {
    if (isDraw) {
      return planDualGridCarpetArt(map, *cb, intent.positions, *cfg,
                                   intent.context, featureSeed,
                                   includeUnchanged, intent.anchorPos);
    }
    if (isErase) {
      return planDualGridCarpetArtErase(map, *cb, intent.positions);
    }
  }
  if (const auto *bb = Brushes::asBrush<Brushes::BorderBrush>(intent.brush);
      bb && supportsDualGridBorder(*bb)) {
    if (isDraw) {
      return planDualGridBorderBrushArt(map, *bb, intent.positions, *cfg,
                                        intent.context, featureSeed,
                                        includeUnchanged, intent.anchorPos);
    }
    if (isErase) {
      return planDualGridBorderBrushArtErase(map, *bb, intent.positions);
    }
  }
  return std::nullopt;
}

class WallResolver final : public AutoborderResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return intent.brush && intent.brush->getType() == Brushes::BrushType::Wall;
  }

  [[nodiscard]] std::vector<Domain::Position>
  expandAffectedPositions(const Domain::ChunkedMap & /*sourceMap*/,
                          const PlacementIntent &intent) const override {
    return expandByOne(intent.positions);
  }

  void applyAndResolve(
      Domain::ChunkedMap &scratchMap, const Domain::ChunkedMap &sourceMap,
      const PlacementIntent &intent,
      const std::vector<Domain::Position> &affected, uint32_t baseSeed,
      std::vector<Domain::Position> *appliedOut = nullptr) const override {
    const auto *wallBrush = Brushes::asBrush<Brushes::WallBrush>(intent.brush);
    if (!wallBrush) return;
    for (const auto &pos : intent.positions) {
      if (intent.mode == PlacementMode::Draw) {
        if (!wallBrush->canDraw(sourceMap, pos)) continue;
        const bool existedBefore = (scratchMap.getTile(pos) != nullptr);
        if (auto *tile = scratchMap.getOrCreateTile(pos)) {
          std::mt19937 tileRng(
              AutoborderEngine::makeWorldTileSeed(baseSeed, pos));
          Brushes::DrawContext tileCtx = intent.context;
          tileCtx.rng = &tileRng;
          if (wallBrush->placeWallTile(*tile, tileCtx).changed) {
            if (appliedOut) appliedOut->push_back(pos);
          } else if (!existedBefore) {
            scratchMap.removeTile(pos);
          }
        }
        continue;
      }
      if (auto *tile = getOrCloneTile(scratchMap, sourceMap, pos)) {
        wallBrush->eraseFromTile(*tile);
        if (Domain::canPruneEmptyTile(sourceMap, *tile)) {
          scratchMap.removeTile(pos);
        }
      }
    }

    if (intent.skipAutoborderRebuild ||
        (intent.mode == PlacementMode::Draw && intent.context.specialAction)) {
      return;
    }
    for (const auto &pos : affected) {
      std::mt19937 tileRng(AutoborderEngine::makeWorldTileSeed(baseSeed, pos));
      wallBrush->rebuildTile(scratchMap, pos, &tileRng);
    }
  }
};

class GroundResolver final : public AutoborderResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return Brushes::isBrush<Brushes::GroundBrush>(intent.brush);
  }

  [[nodiscard]] bool
  planWithScratch(const ScratchPlanContext &ctx) const override {
    const auto *groundBrush =
        Brushes::asBrush<Brushes::GroundBrush>(ctx.localIntent.brush);
    if (!groundBrush) return true;

    auto &scratch = ctx.scratch;
    auto &localIntent = ctx.localIntent;
    const auto &map = ctx.sourceMap;

    for (const auto &pos : localIntent.positions) {
      (void)scratch.footprintMask.set(pos);
    }
    if (scratch.footprintMask.empty()) return true;

    if (localIntent.skipAutoborderRebuild) {
      for (const auto &pos : localIntent.positions) {
        (void)scratch.affectedMask.set(pos);
        (void)scratch.readMask.set(pos);
      }
      if (scratch.affectedMask.empty()) return true;
    } else {
      scratch.footprintMask.dilate3x3(scratch.affectedMask);
      if (ctx.applyProtection) {
        extractSortedPositions(scratch.affectedMask, scratch.affectedPositions);
        scratch.affectedPositions = filterProtectedAffectedPositions(
            map, localIntent.brush, ctx.anchor, scratch.affectedPositions,
            localIntent.context, localIntent.context.protectWalls,
            localIntent.context.protectMountains);
        scratch.affectedMask.clear();
        for (const auto &pos : scratch.affectedPositions) {
          (void)scratch.affectedMask.set(pos);
        }
      }
      if (scratch.affectedMask.empty()) return true;

      scratch.affectedMask.dilate3x3(scratch.readMask);
    }
    scratch.cloneReadMask(map);
    scratch.markTouchedMask(scratch.affectedMask);

    if (localIntent.mode == PlacementMode::Draw) {
      uint64_t totalWeight = 0u;
      uint16_t firstNonZeroId = 0u;
      for (const auto &[id, chance] : groundBrush->getGroundItems()) {
        if (chance == 0u) continue;
        if (firstNonZeroId == 0u) firstNonZeroId = id;
        totalWeight += static_cast<uint64_t>(chance);
      }

      const bool useBrushRngDirectDraw =
          localIntent.skipAutoborderRebuild &&
          localIntent.context.brushSettings != nullptr &&
          !localIntent.context.brushSettings->getAutoBorder();

      for (const auto &pos : localIntent.positions) {
        if (!groundBrush->canDraw(map, pos)) continue;
        const bool existedBefore = (scratch.scratchMap.getTile(pos) != nullptr);
        if (auto *tile = scratch.scratchMap.getOrCreateTile(pos)) {
          bool placed = false;
          if (useBrushRngDirectDraw) {
            std::mt19937 tileRng(
                AutoborderEngine::makeWorldTileSeed(ctx.baseSeed, pos));
            Brushes::DrawContext tileCtx = localIntent.context;
            tileCtx.rng = &tileRng;
            placed = groundBrush->placeGroundTile(*tile, tileCtx);
          } else {
            placed = placeGroundTileWorldSeeded(
                *tile, *groundBrush, localIntent.context, totalWeight,
                firstNonZeroId, ctx.baseSeed, pos);
          }
          if (placed) {
            (void)scratch.appliedMask.set(pos);
            scratch.markTouched(pos);
          } else if (!existedBefore) {
            (void)scratch.scratchMap.removeTile(pos);
          }
        }
      }

      if (!localIntent.skipAutoborderRebuild) {
        scratch.appliedMask.erode3x3(scratch.interiorMask);
        const auto *registry = localIntent.context.brushRegistry;

        scratch.affectedMask.forEachPosition([&](const Domain::Position &pos) {
          const Domain::Tile *scratchTile = scratch.scratchMap.getTile(pos);
          const bool canSkipInteriorRebuild =
              registry != nullptr && scratchTile != nullptr &&
              scratchTile->hasGround() && scratch.interiorMask.contains(pos) &&
              (scratchTile->getItems().empty() ||
               !Brushes::GroundBorderUpdater::hasAnyBorderOrBorderBrushItem(
                   *scratchTile, *registry)) &&
              Brushes::GroundBrush::resolveBorderBaseGroundId(
                  *registry, scratchTile->getGround()) == 0u;
          if (canSkipInteriorRebuild) return;

          std::mt19937 tileRng(
              AutoborderEngine::makeWorldTileSeed(ctx.baseSeed, pos));
          localIntent.context.rng = &tileRng;
          rebuildGroundPreservingMetadata(scratch.scratchMap, map, pos,
                                          *groundBrush, localIntent.context);
        });
      }
    } else {
      for (const auto &pos : localIntent.positions) {
        if (auto *tile = getOrCloneTile(scratch.scratchMap, map, pos)) {
          groundBrush->eraseFromTile(*tile);
          if (Domain::canPruneEmptyTile(map, *tile)) {
            (void)scratch.scratchMap.removeTile(pos);
          }
        }
      }
      if (!localIntent.skipAutoborderRebuild) {
        scratch.affectedMask.forEachPosition([&](const Domain::Position &pos) {
          std::mt19937 tileRng(
              AutoborderEngine::makeWorldTileSeed(ctx.baseSeed, pos));
          localIntent.context.rng = &tileRng;
          rebuildGroundPreservingMetadata(scratch.scratchMap, map, pos,
                                          *groundBrush, localIntent.context);
        });
      }
    }

    const bool keepApplied =
        ctx.includeUnchangedFootprint &&
        localIntent.mode == PlacementMode::Draw;
    ctx.outDiffs.reserve(scratch.affectedMask.tileCount());
    scratch.affectedMask.forEachPosition([&](const Domain::Position &pos) {
      const auto *before = map.getTile(pos);
      const auto *after = scratch.scratchMap.getTile(pos);
      if (sameTileState(before, after)) {
        if (!keepApplied || after == nullptr ||
            !scratch.appliedMask.contains(pos)) {
          return;
        }
      }
      ctx.outDiffs.push_back(TileDiff{
          .position = pos,
          .after = after ? scratch.scratchMap.removeTile(pos) : nullptr,
      });
    });
    return true;
  }
};

} // namespace

uint32_t
AutoborderEngine::makeIntentBaseSeed(const PlacementIntent &intent) noexcept {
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
  if (intent.seed != 0u) {
    Utils::mixSeed(seed, intent.seed);
  }
  return seed;
}

uint32_t
AutoborderEngine::makeWorldTileSeed(uint32_t baseSeed,
                                    const Domain::Position &pos) noexcept {
  uint32_t h = baseSeed ^ Utils::kFnvOffsetBasis;
  Utils::mixSeed(h, static_cast<uint32_t>(pos.x) * 0x9E3779B1u);
  Utils::mixSeed(h, static_cast<uint32_t>(pos.y) * 0x85EBCA77u);
  Utils::mixSeed(h, static_cast<uint32_t>(pos.z) * 0xC2B2AE3Du);
  h ^= h >> 16;
  h *= 0x7FEB352Du;
  h ^= h >> 15;
  h *= 0x846CA68Bu;
  h ^= h >> 16;
  return h;
}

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
  const ::MapEditor::Brushes::AutoborderExperimentalConfig *effectiveExpCfg =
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
    if (resolver->canResolve(intent)) return resolver.get();
  }
  return nullptr;
}

void AutoborderEngine::planInto(const Domain::ChunkedMap &map,
                                const PlacementIntent &intent,
                                AutoborderScratch &scratch,
                                TileDiffList &outDiffs,
                                bool includeUnchangedFootprint) const {
  planInternal(map, intent, scratch, outDiffs, includeUnchangedFootprint);
}

void AutoborderEngine::planInternal(const Domain::ChunkedMap &map,
                                    const PlacementIntent &intent,
                                    AutoborderScratch &scratch,
                                    TileDiffList &outDiffs,
                                    bool includeUnchangedFootprint) const {
  outDiffs.clear();
  const auto *resolver = findResolver(intent);
  if (!resolver) return;

  PlacementIntent localIntent = intent;
  const ::MapEditor::Brushes::AutoborderExperimentalConfig *effectiveExpCfg =
      resolveEffectiveExpCfg(intent);
  localIntent.experimentalConfig = effectiveExpCfg;
  localIntent.context.experimentalConfig = effectiveExpCfg;
  localIntent.context.activeStrokeBrush =
      intent.context.activeStrokeBrush ? intent.context.activeStrokeBrush
                                       : intent.brush;

  const auto brushType = localIntent.brush ? localIntent.brush->getType()
                                           : Brushes::BrushType::Raw;
  const bool supportsStructureProtection =
      localIntent.brush &&
      localIntent.brush->getTraits().supportsStructureProtection;
  const bool supportsFeathering = supportsStructureProtection;
  const bool isGround = (brushType == Brushes::BrushType::Ground);
  const bool isCarpet = (brushType == Brushes::BrushType::Carpet);

  const uint32_t featureSeed =
      ::MapEditor::Brushes::computeWorldStableFeatureSeed(localIntent.brush,
                                                          localIntent.seed);
  localIntent.context.autoApplyOptionalBorder =
      !localIntent.skipAutoborderRebuild &&
      localIntent.mode == PlacementMode::Draw && isGround &&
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

  if (!localIntent.skipAutoborderRebuild) {
    if (auto dualGrid = tryPlanDualGridBorderArt(
            map, localIntent, effectiveExpCfg, featureSeed,
            includeUnchangedFootprint)) {
      outDiffs = std::move(*dualGrid);
      return;
    }
  }

  const Domain::Position anchor =
      localIntent.anchorPos.value_or(computeCentroidAnchor(localIntent.positions));
  if (!localIntent.skipAutoborderRebuild && !localIntent.skipFeathering &&
      localIntent.mode == PlacementMode::Draw && supportsFeathering &&
      effectiveExpCfg != nullptr && effectiveExpCfg->enable_edge_feathering &&
      effectiveExpCfg->edge_feathering_strength > 0.0f) {
    localIntent.positions = ::MapEditor::Brushes::applyOrganicFeathering(
        localIntent.positions, featureSeed,
        effectiveExpCfg->edge_feathering_strength,
        effectiveExpCfg->edge_feathering_scale);
    if (localIntent.positions.empty()) return;
  }
  if (!localIntent.skipStructureFilter && applyProtection) {
    localIntent.positions = filterProtectedPositions(
        map, localIntent.brush, anchor, localIntent.positions,
        localIntent.context, localIntent.context.protectWalls,
        localIntent.context.protectMountains);
    if (localIntent.positions.empty()) return;
  }

  scratch.clearForPlan();
  ScratchMapCleanGuard cleanGuard{scratch};
  const uint32_t baseSeed = makeIntentBaseSeed(localIntent);

  if (resolver->planWithScratch(ScratchPlanContext{
          .sourceMap = map,
          .localIntent = localIntent,
          .anchor = anchor,
          .baseSeed = baseSeed,
          .applyProtection = applyProtection,
          .includeUnchangedFootprint = includeUnchangedFootprint,
          .scratch = scratch,
          .outDiffs = outDiffs,
      })) {
    return;
  }

  const bool carpetStackMode = isCarpet && resolveCarpetStackMode(localIntent);
  if (localIntent.skipAutoborderRebuild) {
    scratch.affectedPositions =
        Utils::dedupeAndSortPositions(localIntent.positions);
  } else if (carpetStackMode) {
    scratch.affectedPositions =
        computeCarpetStackAffected(map, localIntent, anchor, applyProtection);
  } else {
    scratch.affectedPositions =
        resolver->expandAffectedPositions(map, localIntent);
    if (applyProtection) {
      scratch.affectedPositions = filterProtectedAffectedPositions(
          map, localIntent.brush, anchor, scratch.affectedPositions,
          localIntent.context, localIntent.context.protectWalls,
          localIntent.context.protectMountains);
    }
  }
  if (scratch.affectedPositions.empty()) return;

  scratch.readPositions =
      localIntent.skipAutoborderRebuild
          ? scratch.affectedPositions
          : resolver->expandReadPositions(localIntent,
                                          scratch.affectedPositions);
  scratch.cloneReadPositions(map, scratch.readPositions);
  scratch.markTouchedPositions(scratch.affectedPositions);
  scratch.markTouchedPositions(localIntent.positions);

  if (includeUnchangedFootprint && localIntent.mode == PlacementMode::Draw) {
    scratch.appliedPositions.reserve(localIntent.positions.size());
    resolver->applyAndResolve(scratch.scratchMap, map, localIntent,
                              scratch.affectedPositions, baseSeed,
                              &scratch.appliedPositions);
    scratch.appliedPositions =
        Utils::dedupeAndSortPositions(std::move(scratch.appliedPositions));
    buildTileDiffsMoveOut(map, scratch.scratchMap, scratch.affectedPositions,
                          &scratch.appliedPositions, outDiffs);
    return;
  }

  resolver->applyAndResolve(scratch.scratchMap, map, localIntent,
                            scratch.affectedPositions, baseSeed);
  buildTileDiffsMoveOut(map, scratch.scratchMap, scratch.affectedPositions,
                        nullptr, outDiffs);
}

} // namespace MapEditor::Services::Autoborder
