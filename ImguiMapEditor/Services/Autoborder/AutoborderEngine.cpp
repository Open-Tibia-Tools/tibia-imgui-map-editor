#include "AutoborderEngine.h"
#include "AutoborderExperimentalConfig.h"
#include "AutoborderFootprintOps.h"
#include "AutoborderResolvers.h"
#include "DualGridBorderPlanner.h"
#include "StructureBarrierFilter.h"

#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Services/BrushSettingsService.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Behaviors/WeightedSelection.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <random>
#include <span>
#include <string_view>
#include <type_traits>

namespace MapEditor::Services::Autoborder {

namespace {

bool sameTileState(const Domain::Tile *lhs, const Domain::Tile *rhs,
                   const Domain::Position &/*pos*/) {
  if (lhs == rhs) return true;
  if (!lhs || !rhs) return false;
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
  if (intent.seed != 0) Utils::mixSeed(seed, intent.seed);
  for (const auto &pos : intent.positions) {
    Utils::mixSeed(seed, static_cast<uint32_t>(pos.x));
    Utils::mixSeed(seed, static_cast<uint32_t>(pos.y));
    Utils::mixSeed(seed, static_cast<uint32_t>(pos.z));
  }
  return seed;
}

Domain::Position computeCentroidAnchor(std::span<const Domain::Position> pts) noexcept {
  if (pts.empty()) return {};
  int64_t minX = pts.front().x, maxX = minX, minY = pts.front().y, maxY = minY;
  for (const auto &p : pts) {
    minX = std::min<int64_t>(minX, p.x); maxX = std::max<int64_t>(maxX, p.x);
    minY = std::min<int64_t>(minY, p.y); maxY = std::max<int64_t>(maxY, p.y);
  }
  return {static_cast<int32_t>(minX + (maxX - minX) / 2),
          static_cast<int32_t>(minY + (maxY - minY) / 2), pts.front().z};
}

void cloneTiles(Domain::ChunkedMap &scratchMap,
                const Domain::ChunkedMap &sourceMap,
                std::span<const Domain::Position> positions) {
  for (const auto &pos : positions)
    if (const auto *tile = sourceMap.getTile(pos)) scratchMap.setTile(pos, tile->clone());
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
      if (!brush->canDraw(sourceMap, pos)) continue;
      const bool existedBefore = (scratchMap.getTile(pos) != nullptr);
      if (auto *tile = scratchMap.getOrCreateTile(pos)) {
        if constexpr (std::is_same_v<decltype(drawFn(*brush, *tile, intent.context)), bool>) {
          if (drawFn(*brush, *tile, intent.context)) {
            if (appliedOut) appliedOut->push_back(pos);
          } else if (!existedBefore) {
            scratchMap.removeTile(pos);
          }
        } else {
          drawFn(*brush, *tile, intent.context);
          if (appliedOut) appliedOut->push_back(pos);
        }
      }
      continue;
    }
    if (auto *tile = getOrCloneTile(scratchMap, sourceMap, pos)) {
      brush->eraseFromTile(*tile);
      if (Domain::canPruneEmptyTile(scratchMap, *tile)) {
        scratchMap.removeTile(pos);
      }
    }
  }
}

TileDiffList buildTileDiffs(
    const Domain::ChunkedMap &beforeMap, Domain::ChunkedMap &afterMap,
    std::span<const Domain::Position> affected,
    const std::vector<Domain::Position> *appliedFootprint = nullptr) {
  TileDiffList diffs;
  diffs.reserve(affected.size());
  for (const auto &pos : affected) {
    const auto *before = beforeMap.getTile(pos);
    const auto *after = afterMap.getTile(pos);
    if (before != nullptr && after == nullptr &&
        Domain::hasMapMetadataAt(beforeMap, pos)) {
      after = afterMap.getOrCreateTile(pos);
    }
    if (sameTileState(before, after, pos)) {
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

class RadiusOneResolver : public AutoborderResolver {
public:
  [[nodiscard]] std::vector<Domain::Position>
  expandAffectedPositions(const PlacementIntent &intent) const override {
    return expandByOne(intent.positions);
  }
};

class WallResolver final : public RadiusOneResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return intent.brush &&
           intent.brush->getType() == MapEditor::Brushes::BrushType::Wall;
  }

  void applyIntent(Domain::ChunkedMap &scratchMap,
                   const Domain::ChunkedMap &sourceMap,
                   const PlacementIntent &intent,
                   std::vector<Domain::Position> *appliedOut = nullptr) const override {
    const auto *wallBrush =
        dynamic_cast<const MapEditor::Brushes::WallBrush *>(intent.brush);
    applyPerTileIntent(
        scratchMap, sourceMap, intent, wallBrush,
        [](const auto &b, Domain::Tile &t, const auto &ctx) -> bool {
          return b.placeWallTile(t, ctx).changed;
        },
        appliedOut);
  }

  void resolve(Domain::ChunkedMap &scratchMap, const PlacementIntent &intent,
               const std::vector<Domain::Position> &affected) const override {
    const auto *wallBrush =
        dynamic_cast<const MapEditor::Brushes::WallBrush *>(intent.brush);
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
    return dynamic_cast<const MapEditor::Brushes::GroundBrush *>(intent.brush) !=
           nullptr;
  }

  void applyIntent(Domain::ChunkedMap &scratchMap,
                   const Domain::ChunkedMap &sourceMap,
                   const PlacementIntent &intent,
                   std::vector<Domain::Position> *appliedOut = nullptr) const override {
    const auto *groundBrush =
        dynamic_cast<const MapEditor::Brushes::GroundBrush *>(intent.brush);
    applyPerTileIntent(
        scratchMap, sourceMap, intent, groundBrush,
        [](const auto &b, Domain::Tile &t, const auto &ctx) {
          return b.placeGroundTile(t, ctx);
        },
        appliedOut);
  }

  void resolve(Domain::ChunkedMap &scratchMap, const PlacementIntent &intent,
               const std::vector<Domain::Position> &affected) const override {
    const auto *groundBrush =
        dynamic_cast<const MapEditor::Brushes::GroundBrush *>(intent.brush);
    if (!groundBrush) {
      return;
    }
    for (const auto &pos : affected) {
      groundBrush->rebuildTile(scratchMap, pos, intent.context);
    }
  }
};

class CarpetResolver final : public RadiusOneResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return dynamic_cast<const MapEditor::Brushes::CarpetBrush *>(intent.brush) !=
           nullptr;
  }

  void applyIntent(Domain::ChunkedMap &scratchMap,
                   const Domain::ChunkedMap &sourceMap,
                   const PlacementIntent &intent,
                   std::vector<Domain::Position> *appliedOut = nullptr) const override {
    const auto *carpetBrush =
        dynamic_cast<const MapEditor::Brushes::CarpetBrush *>(intent.brush);
    applyPerTileIntent(
        scratchMap, sourceMap, intent, carpetBrush,
        [](const auto &b, Domain::Tile &t, const auto &ctx) {
          b.placeCenterTile(t, ctx);
        },
        appliedOut);
  }

  void resolve(Domain::ChunkedMap &scratchMap, const PlacementIntent &intent,
               const std::vector<Domain::Position> &affected) const override {
    const auto *carpetBrush =
        dynamic_cast<const MapEditor::Brushes::CarpetBrush *>(intent.brush);
    if (!carpetBrush) {
      return;
    }
    const auto *registry = intent.context.brushRegistry;
    std::vector<const MapEditor::Brushes::CarpetBrush *> carpets;
    for (const auto &pos : affected) {
      carpets.clear();
      carpets.push_back(carpetBrush);
      if (registry) {
        if (const auto *tile = scratchMap.getTile(pos)) {
          for (const auto &item : tile->getItems()) {
            if (!item) continue;
            for (auto *b : registry->getBrushesForItem(static_cast<uint16_t>(item->getServerId()))) {
              if (const auto *cb = dynamic_cast<const MapEditor::Brushes::CarpetBrush *>(b);
                  cb && std::find(carpets.begin(), carpets.end(), cb) == carpets.end()) {
                carpets.push_back(cb);
              }
            }
          }
        }
      }
      for (const auto *cb : carpets) cb->rebuildTile(scratchMap, pos, intent.context.rng);
    }
  }
};

class TableResolver final : public RadiusOneResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return dynamic_cast<const MapEditor::Brushes::TableBrush *>(intent.brush) !=
           nullptr;
  }

  void applyIntent(Domain::ChunkedMap &scratchMap,
                   const Domain::ChunkedMap &sourceMap,
                   const PlacementIntent &intent,
                   std::vector<Domain::Position> *appliedOut = nullptr) const override {
    const auto *tableBrush =
        dynamic_cast<const MapEditor::Brushes::TableBrush *>(intent.brush);
    applyPerTileIntent(
        scratchMap, sourceMap, intent, tableBrush,
        [](const auto &b, Domain::Tile &t, const auto &ctx) {
          b.placeAloneTile(t, ctx);
        },
        appliedOut);
  }

  void resolve(Domain::ChunkedMap &scratchMap, const PlacementIntent &intent,
               const std::vector<Domain::Position> &affected) const override {
    const auto *tableBrush =
        dynamic_cast<const MapEditor::Brushes::TableBrush *>(intent.brush);
    if (!tableBrush) {
      return;
    }
    for (const auto &pos : affected) {
      tableBrush->rebuildTile(scratchMap, pos, intent.context.rng);
    }
  }
};

} // namespace

AutoborderEngine::AutoborderEngine() {
  resolvers_.push_back(createWallDecorationResolver());
  resolvers_.push_back(std::make_unique<WallResolver>());
  resolvers_.push_back(std::make_unique<GroundResolver>());
  resolvers_.push_back(std::make_unique<CarpetResolver>());
  resolvers_.push_back(std::make_unique<TableResolver>());
  resolvers_.push_back(createOptionalBorderResolver());
  resolvers_.push_back(createEraserResolver());
}

AutoborderEngine::~AutoborderEngine() = default;

bool AutoborderEngine::canPlan(const PlacementIntent &intent) const {
  const bool isOptionalBorder =
      intent.brush &&
      intent.brush->getType() == MapEditor::Brushes::BrushType::OptionalBorder;
  const AutoborderExperimentalConfig *effectiveExpCfg =
      intent.experimentalConfig
          ? intent.experimentalConfig
          : (intent.context.experimentalConfig
                 ? intent.context.experimentalConfig
                 : (intent.context.brushSettings
                        ? &intent.context.brushSettings
                               ->getExperimentalAutoborder()
                        : nullptr));
  bool isDualGridBorderArt = false;
  if (intent.brush && effectiveExpCfg != nullptr &&
      effectiveExpCfg->enable_border_art) {
    const auto bt = intent.brush->getType();
    if (bt == MapEditor::Brushes::BrushType::Ground) {
      isDualGridBorderArt = true;
    } else if (bt == MapEditor::Brushes::BrushType::Carpet) {
      if (const auto *cb =
              dynamic_cast<const MapEditor::Brushes::CarpetBrush *>(
                  intent.brush);
          cb && supportsDualGridCarpet(*cb)) {
        isDualGridBorderArt = true;
      }
    }
  }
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

TileDiffList AutoborderEngine::planInternal(const Domain::ChunkedMap &map,
                                            const PlacementIntent &intent,
                                            bool includeUnchangedFootprint) const {
  const auto *resolver = findResolver(intent);
  if (!resolver) {
    return {};
  }

  PlacementIntent localIntent = intent;
  const AutoborderExperimentalConfig *effectiveExpCfg =
      intent.experimentalConfig
          ? intent.experimentalConfig
          : (intent.context.experimentalConfig
                 ? intent.context.experimentalConfig
                 : (intent.context.brushSettings
                        ? &intent.context.brushSettings
                               ->getExperimentalAutoborder()
                        : nullptr));
  localIntent.experimentalConfig = effectiveExpCfg;
  localIntent.context.experimentalConfig = effectiveExpCfg;
  localIntent.context.activeStrokeBrush =
      intent.context.activeStrokeBrush ? intent.context.activeStrokeBrush
                                       : intent.brush;
  const bool isGroundOrCarpet =
      localIntent.brush &&
      (localIntent.brush->getType() == MapEditor::Brushes::BrushType::Ground ||
       localIntent.brush->getType() == MapEditor::Brushes::BrushType::Carpet);
  const auto *groundBrushPtr =
      dynamic_cast<const MapEditor::Brushes::GroundBrush *>(localIntent.brush);
  const uint32_t featureSeed =
      computeWorldStableFeatureSeed(localIntent.brush, localIntent.seed);
  localIntent.context.autoApplyOptionalBorder =
      localIntent.mode == PlacementMode::Draw && groundBrushPtr != nullptr &&
      localIntent.context.brushSettings != nullptr &&
      localIntent.context.brushSettings->getAutoBorder() &&
      localIntent.context.brushSettings->getAlwaysApplyOptionalBorder();
  if (localIntent.mode == PlacementMode::Draw && isGroundOrCarpet &&
      localIntent.context.brushSettings != nullptr) {
    localIntent.context.protectWalls =
        localIntent.context.brushSettings->getProtectWalls();
    localIntent.context.protectMountains =
        localIntent.context.brushSettings->getProtectMountains();
  }
  const bool applyProtection =
      localIntent.mode == PlacementMode::Draw && isGroundOrCarpet &&
      (localIntent.context.protectWalls || localIntent.context.protectMountains);

  if (groundBrushPtr != nullptr && effectiveExpCfg != nullptr &&
      effectiveExpCfg->enable_border_art) {
    if (localIntent.mode == PlacementMode::Draw)
      return planDualGridBorderArt(map, *groundBrushPtr, localIntent.positions,
                                   *effectiveExpCfg, localIntent.context,
                                   featureSeed, includeUnchangedFootprint,
                                   localIntent.anchorPos);
    if (localIntent.mode == PlacementMode::Erase)
      return planDualGridBorderArtErase(map, *groundBrushPtr,
                                        localIntent.positions,
                                        is25DCliffGroundBrush(*groundBrushPtr));
  }

  if (const auto *carpetBrush =
          dynamic_cast<const MapEditor::Brushes::CarpetBrush *>(localIntent.brush);
      carpetBrush != nullptr && effectiveExpCfg != nullptr &&
      effectiveExpCfg->enable_border_art && supportsDualGridCarpet(*carpetBrush)) {
    if (localIntent.mode == PlacementMode::Draw)
      return planDualGridCarpetArt(map, *carpetBrush, localIntent.positions,
                                   *effectiveExpCfg, localIntent.context,
                                   featureSeed, includeUnchangedFootprint,
                                   localIntent.anchorPos);
    if (localIntent.mode == PlacementMode::Erase)
      return planDualGridCarpetArtErase(map, *carpetBrush, localIntent.positions);
  }

  const Domain::Position anchor =
      localIntent.anchorPos.value_or(computeCentroidAnchor(localIntent.positions));
  if (!localIntent.skipFeathering && localIntent.mode == PlacementMode::Draw &&
      isGroundOrCarpet && effectiveExpCfg != nullptr &&
      effectiveExpCfg->enable_edge_feathering &&
      effectiveExpCfg->edge_feathering_strength > 0.0f) {
    localIntent.positions = applyOrganicFeathering(
        localIntent.positions, featureSeed,
        effectiveExpCfg->edge_feathering_strength,
        effectiveExpCfg->edge_feathering_scale);
    if (localIntent.positions.empty()) return {};
  }
  if (!localIntent.skipStructureFilter && applyProtection) {
    localIntent.positions = filterProtectedPositions(
        map, localIntent.brush, anchor, localIntent.positions,
        localIntent.context, localIntent.context.protectWalls,
        localIntent.context.protectMountains);
    if (localIntent.positions.empty()) return {};
  }

  auto affected = resolver->expandAffectedPositions(localIntent);
  if (applyProtection) {
    affected = filterProtectedAffectedPositions(
        map, localIntent.brush, anchor, affected, localIntent.context,
        localIntent.context.protectWalls, localIntent.context.protectMountains);
    if (affected.empty()) return {};
  }
  auto readPositions = expandByOne(affected);

  Domain::ChunkedMap scratchMap;
  cloneTiles(scratchMap, map, readPositions);
  std::mt19937 localRng(deterministicSeed(localIntent));
  localIntent.context.rng = &localRng;
  if (includeUnchangedFootprint && localIntent.mode == PlacementMode::Draw) {
    std::vector<Domain::Position> appliedPositions;
    appliedPositions.reserve(localIntent.positions.size());
    resolver->applyIntent(scratchMap, map, localIntent, &appliedPositions);
    resolver->resolve(scratchMap, localIntent, affected);
    std::sort(appliedPositions.begin(), appliedPositions.end());
    appliedPositions.erase(
        std::unique(appliedPositions.begin(), appliedPositions.end()),
        appliedPositions.end());
    return buildTileDiffs(map, scratchMap, affected, &appliedPositions);
  }
  resolver->applyIntent(scratchMap, map, localIntent);
  resolver->resolve(scratchMap, localIntent, affected);

  return buildTileDiffs(map, scratchMap, affected);
}

} // namespace MapEditor::Services::Autoborder
