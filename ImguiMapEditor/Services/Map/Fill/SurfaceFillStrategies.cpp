#include "SurfaceFillStrategies.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/Autoborder/StructureBarrierFilter.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Utils/HashUtils.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <random>
#include <span>
#include <type_traits>
#include <vector>

namespace MapEditor::Services::Map::Fill {

namespace {
constexpr size_t kMaxSurfaceFillTiles = 2048;
constexpr size_t kMaxDecoFillTiles = 4096;
constexpr int32_t kMaxSurfaceRadius = 128;
constexpr int32_t kMaxDecoRadius = 256;

template <typename BucketsT>
[[nodiscard]] bool hasPositiveEntry(const BucketsT &buckets) noexcept {
  for (const auto &bucket : buckets) {
    for (const auto &[id, weight] : bucket) {
      if (id != 0 && weight > 0) {
        return true;
      }
    }
  }
  return false;
}

template <typename BrushT>
constexpr ::MapEditor::Brushes::BrushType expectedSurfaceBrushType() noexcept {
  return std::is_same_v<BrushT, ::MapEditor::Brushes::CarpetBrush>
             ? ::MapEditor::Brushes::BrushType::Carpet
             : ::MapEditor::Brushes::BrushType::Table;
}

template <typename BrushT>
const BrushT *findBrushOnTile(
    const Domain::Tile *tile,
    const ::MapEditor::Brushes::BrushRegistry &registry) {
  if (!tile) {
    return nullptr;
  }
  constexpr auto kExpectedType = expectedSurfaceBrushType<BrushT>();
  const auto &items = tile->getItems();
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    if (!*it) {
      continue;
    }
    if (const auto *b = ::MapEditor::Brushes::asBrush<BrushT>(
            ::MapEditor::Brushes::Helpers::resolveAlignedBrushForItem(
                it->get(), registry, kExpectedType));
        b && b->ownsItem(it->get())) {
      return b;
    }
  }
  return nullptr;
}

template <typename BrushT>
std::vector<Domain::Position> collectConnectedBrushTiles(
    const Domain::ChunkedMap &map, const BrushT &sourceBrush,
    const ::MapEditor::Brushes::BrushRegistry &registry,
    const Domain::Position &startPos, size_t maxTiles, int32_t maxRadius,
    bool *outCapped) {
  return collectBoundedCardinalRegion(
      map, startPos, maxTiles, maxRadius,
      [&sourceBrush, &registry](const Domain::Tile *t) {
        return tileHasExactSurfaceBrush(t, sourceBrush, registry);
      },
      outCapped);
}

template <typename BrushT>
std::vector<Domain::Position> collectAlignedFillTargets(
    const FillContext &ctx, const BrushT &targetBrush,
    const Domain::Position &cursorPos,
    std::span<const Domain::Position> selectionMask, FillPlan &out,
    const BrushT *&sourceBrush, bool &swappingSource) {
  std::vector<Domain::Position> targets;
  if (!selectionMask.empty()) {
    out.selectionMasked = true;
    const auto normalized = normalizeSelectionMask(selectionMask);
    if (!isCursorInsideSelectionMask(cursorPos, normalized)) {
      return targets;
    }
    const bool protectMountains =
        std::is_same_v<BrushT, ::MapEditor::Brushes::CarpetBrush> &&
        !ctx.eraseMode && ctx.brushSettings &&
        ctx.brushSettings->getProtectMountains();
    for (const auto &p : normalized) {
      if (!withinMapBounds(*ctx.map, p.x, p.y, p.z)) {
        continue;
      }
      const auto *t = ctx.map->getTile(p);
      if (!t || (!ctx.eraseMode && !t->hasGround())) {
        continue;
      }
      if (protectMountains &&
          Autoborder::isMountainStructureTile(*t, &targetBrush, ctx.registry,
                                              ctx.clientData)) {
        continue;
      }
      if (targets.size() >= kMaxSurfaceFillTiles) {
        out.capped = true;
        break;
      }
      targets.push_back(p);
    }
    return targets;
  }

  const auto *startTile = ctx.map->getTile(cursorPos);
  sourceBrush = findBrushOnTile<BrushT>(startTile, *ctx.registry);
  if (ctx.eraseMode) {
    if (!sourceBrush) {
      return targets;
    }
    return collectConnectedBrushTiles(*ctx.map, *sourceBrush, *ctx.registry,
                                      cursorPos, kMaxSurfaceFillTiles,
                                      kMaxSurfaceRadius, &out.capped);
  }
  if (sourceBrush && sourceBrush != &targetBrush) {
    swappingSource = true;
    return collectConnectedBrushTiles(*ctx.map, *sourceBrush, *ctx.registry,
                                      cursorPos, kMaxSurfaceFillTiles,
                                      kMaxSurfaceRadius, &out.capped);
  }
  // Unmasked Carpet/Table bucket only swaps/erases connected regions;
  // empty-floor filling requires an explicit selection mask.
  return targets;
}

template <typename BrushT>
void buildAlignedFillHalos(const FillContext &ctx, const BrushT &targetBrush,
                           const BrushT *sourceBrush,
                           const std::vector<Domain::Position> &targets,
                           bool stackMode,
                           std::vector<Domain::Position> &stackScope,
                           std::vector<Domain::Position> &rebuildHalo,
                           std::vector<Domain::Position> &cloneHalo) {
  constexpr bool isCarpet =
      std::is_same_v<BrushT, ::MapEditor::Brushes::CarpetBrush>;
  if constexpr (isCarpet) {
    if (stackMode) {
      stackScope = Utils::dedupeAndSortPositions(targets);
      rebuildHalo = stackScope;
      cloneHalo = stackScope;
      return;
    }
  }

  rebuildHalo = gatherChebyshevHalo(*ctx.map, targets, 1);
  if constexpr (isCarpet) {
    if (ctx.autoBorder) {
      const ::MapEditor::Brushes::CarpetBrush *primary =
          (ctx.eraseMode && sourceBrush && sourceBrush != &targetBrush)
              ? sourceBrush
              : &targetBrush;
      ::MapEditor::Brushes::expandCarpetStraightRunsForTiles(
          *ctx.map, ctx.registry, targets, primary, true, rebuildHalo);
    }
  }
  // Clone a read-only halo around rebuildHalo (radius 2 for auto-bordered
  // carpets so straight-run endpoints see all 8 neighbors in scratch).
  const int32_t cloneRadius = (isCarpet && ctx.autoBorder) ? 2 : 1;
  cloneHalo = gatherChebyshevHalo(*ctx.map, rebuildHalo, cloneRadius);
}

template <typename BrushT>
std::vector<Domain::Position> applyAlignedFillTargets(
    const FillContext &ctx, const BrushT &targetBrush,
    const BrushT *sourceBrush, const std::vector<Domain::Position> &targets,
    bool swappingSource, bool selectionMasked, bool stackMode,
    Domain::ChunkedMap &scratch,
    const ::MapEditor::Brushes::DrawContext &drawCtx,
    std::vector<const BrushT *> &touchedBrushes) {
  constexpr bool isCarpet =
      std::is_same_v<BrushT, ::MapEditor::Brushes::CarpetBrush>;
  constexpr auto kExpectedType = expectedSurfaceBrushType<BrushT>();

  auto trackBrush = [&touchedBrushes](const BrushT *b) {
    if (b && std::find(touchedBrushes.begin(), touchedBrushes.end(), b) ==
                 touchedBrushes.end()) {
      touchedBrushes.push_back(b);
    }
  };
  if (!ctx.eraseMode || !sourceBrush || sourceBrush == &targetBrush) {
    trackBrush(&targetBrush);
  }
  if (sourceBrush) {
    trackBrush(sourceBrush);
  }

  const bool carpetStackDraw = isCarpet && stackMode && !ctx.eraseMode;
  std::vector<Domain::Position> appliedTargets;
  appliedTargets.reserve(targets.size());
  std::vector<const BrushT *> tileBrushes;

  for (const auto &pos : targets) {
    auto *tile = scratch.getTile(pos);
    if (!tile) {
      continue;
    }
    if (ctx.eraseMode) {
      bool erasedOnTile = false;
      if (sourceBrush) {
        erasedOnTile = sourceBrush->eraseFromTile(*tile);
      } else {
        tileBrushes.clear();
        ::MapEditor::Brushes::Helpers::collectAlignedBrushesOnTile<BrushT>(
            *tile, *ctx.registry, kExpectedType, nullptr, tileBrushes);
        for (const auto *existing : tileBrushes) {
          trackBrush(existing);
          erasedOnTile |= existing->eraseFromTile(*tile);
        }
      }
      if (erasedOnTile) {
        appliedTargets.push_back(pos);
      }
      continue;
    }

    if (swappingSource && sourceBrush) {
      sourceBrush->eraseFromTile(*tile);
    } else if (selectionMasked && !carpetStackDraw) {
      tileBrushes.clear();
      ::MapEditor::Brushes::Helpers::collectAlignedBrushesOnTile<BrushT>(
          *tile, *ctx.registry, kExpectedType, &targetBrush, tileBrushes);
      for (const auto *existing : tileBrushes) {
        trackBrush(existing);
        existing->eraseFromTile(*tile);
      }
    }

    bool placed = false;
    if constexpr (isCarpet) {
      placed = carpetStackDraw ? targetBrush.placeStackedTile(*tile, drawCtx)
                               : targetBrush.placeCenterTile(*tile, drawCtx);
    } else {
      placed = targetBrush.placeAloneTile(*tile, drawCtx);
    }
    if (placed) {
      appliedTargets.push_back(pos);
    }
  }

  return appliedTargets;
}

template <typename BrushT>
void rebuildAlignedFillTiles(
    const FillContext &ctx, const BrushT &targetBrush, bool stackMode,
    std::span<const Domain::Position> stackScope,
    std::span<const Domain::Position> rebuildHalo,
    std::type_identity_t<std::span<const BrushT *const>> touchedBrushes,
    Domain::ChunkedMap &scratch,
    const ::MapEditor::Brushes::DrawContext &drawCtx, std::mt19937 &rng) {
  if (!ctx.autoBorder) {
    return;
  }
  constexpr bool isCarpet =
      std::is_same_v<BrushT, ::MapEditor::Brushes::CarpetBrush>;
  if constexpr (isCarpet) {
    if (stackMode) {
      if (!ctx.eraseMode) {
        for (const auto &pos : stackScope) {
          targetBrush.rebuildStackedTile(scratch, pos, stackScope, &rng,
                                         &drawCtx);
        }
      }
      return;
    }
  }

  for (const auto &pos : rebuildHalo) {
    if (!scratch.getTile(pos)) {
      continue;
    }
    for (const auto *b : touchedBrushes) {
      ::MapEditor::Brushes::DrawContext rebuildCtx = drawCtx;
      rebuildCtx.ownerBrushId = ctx.registry->getBrushId(b);
      b->rebuildTile(scratch, pos, &rng, &rebuildCtx);
    }
  }
}

template <typename BrushT>
FillPlan planAlignedSurface(const FillContext &ctx, const BrushT &targetBrush,
                            const Domain::Position &cursorPos,
                            std::span<const Domain::Position> selectionMask) {
  FillPlan out;
  out.eraseMode = ctx.eraseMode;
  out.targetBrushName = targetBrush.getName();

  // Check-before-erase guard: never wipe existing carpets/tables if the target
  // brush has no positive-chance drawable item in any bucket.
  if (!ctx.eraseMode && !hasDrawableSurfaceItems(targetBrush)) {
    return out;
  }

  bool swappingSource = false;
  const BrushT *sourceBrush = nullptr;
  const auto targets = collectAlignedFillTargets(
      ctx, targetBrush, cursorPos, selectionMask, out, sourceBrush,
      swappingSource);
  if (targets.empty()) {
    return out;
  }

  constexpr bool isCarpet =
      std::is_same_v<BrushT, ::MapEditor::Brushes::CarpetBrush>;
  const bool stackMode =
      isCarpet && ctx.brushSettings && ctx.brushSettings->getCarpetStackMode();

  std::vector<Domain::Position> stackScope;
  std::vector<Domain::Position> rebuildHalo;
  std::vector<Domain::Position> cloneHalo;
  buildAlignedFillHalos(ctx, targetBrush, sourceBrush, targets, stackMode,
                        stackScope, rebuildHalo, cloneHalo);

  Domain::ChunkedMap scratch;
  for (const auto &p : cloneHalo) {
    if (const auto *existing = ctx.map->getTile(p)) {
      scratch.setTile(p, existing->clone());
    }
  }

  uint32_t seed = ctx.seed != 0u ? ctx.seed : Utils::kFnvOffsetBasis;
  Utils::mixSeed(seed, targetBrush.getName());
  std::mt19937 rng(seed);
  ::MapEditor::Brushes::DrawContext drawCtx;
  drawCtx.brushRegistry = ctx.registry;
  drawCtx.brushSettings = ctx.brushSettings;
  drawCtx.clientData = ctx.clientData;
  drawCtx.ownerBrushId = ctx.registry->getBrushId(&targetBrush);
  drawCtx.rng = &rng;
  drawCtx.experimentalConfig = ctx.experimentalConfig;

  std::vector<const BrushT *> touchedBrushes;
  auto appliedTargets = applyAlignedFillTargets(
      ctx, targetBrush, sourceBrush, targets, swappingSource,
      out.selectionMasked, stackMode, scratch, drawCtx, touchedBrushes);

  if (!appliedTargets.empty()) {
    rebuildAlignedFillTiles(ctx, targetBrush, stackMode, stackScope,
                            rebuildHalo, touchedBrushes, scratch, drawCtx, rng);
  }

  for (const auto &pos : rebuildHalo) {
    const auto *before = ctx.map->getTile(pos);
    const auto *after = scratch.getTile(pos);
    if (after && ctx.eraseMode && before && !before->hasSameState(after) &&
        Domain::canPruneEmptyTile(*ctx.map, *after)) {
      after = nullptr;
    }
    const bool differs =
        (before == nullptr) != (after == nullptr) ||
        (before && after && !before->hasSameState(after));
    if (differs) {
      out.diffs.push_back(
          {.position = pos, .after = after ? after->clone() : nullptr});
    }
  }

  out.affectedPositions = std::move(appliedTargets);
  out.valid = !out.diffs.empty();
  if (out.valid && out.capped) {
    out.capWarning =
        "Surface fill stopped at the safety limit (2,048 tiles / 128-tile radius).";
  }
  return out;
}

} // namespace

const ::MapEditor::Brushes::IBrush *resolveTopSurfaceBrush(
    const Domain::Tile *tile,
    const ::MapEditor::Brushes::BrushRegistry &registry,
    ::MapEditor::Brushes::BrushType brushType) {
  if (brushType == ::MapEditor::Brushes::BrushType::Carpet) {
    return findBrushOnTile<::MapEditor::Brushes::CarpetBrush>(tile, registry);
  }
  if (brushType == ::MapEditor::Brushes::BrushType::Table) {
    return findBrushOnTile<::MapEditor::Brushes::TableBrush>(tile, registry);
  }
  return nullptr;
}

bool hasDrawableSurfaceItems(
    const ::MapEditor::Brushes::IBrush &brush) noexcept {
  if (const auto *carpet =
          ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::CarpetBrush>(
              &brush)) {
    return hasPositiveEntry(carpet->getItemsByEdge());
  }
  if (const auto *table =
          ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::TableBrush>(
              &brush)) {
    return hasPositiveEntry(table->getItemsByAlign());
  }
  return false;
}

bool tileHasExactSurfaceBrush(
    const Domain::Tile *tile, const ::MapEditor::Brushes::IBrush &brush,
    const ::MapEditor::Brushes::BrushRegistry &registry) {
  if (!tile) {
    return false;
  }
  const bool isCarpet =
      brush.getType() == ::MapEditor::Brushes::BrushType::Carpet;
  for (const auto &item : tile->getItems()) {
    if (!item) {
      continue;
    }
    if (isCarpet &&
        ::MapEditor::Brushes::Helpers::isItemGroundBorder(item.get(),
                                                          registry)) {
      continue;
    }
    if (brush.ownsItem(item.get())) {
      return true;
    }
  }
  return false;
}

bool CarpetTableFillStrategy::supports(
    const ::MapEditor::Brushes::IBrush &brush) const noexcept {
  const auto type = brush.getType();
  return type == ::MapEditor::Brushes::BrushType::Carpet ||
         type == ::MapEditor::Brushes::BrushType::Table;
}

FillPlan CarpetTableFillStrategy::plan(
    const FillContext &ctx, const Domain::Position &cursorPos,
    std::span<const Domain::Position> selectionMask) const {
  if (!ctx.map || !ctx.brush || !ctx.registry) {
    return {};
  }
  if (const auto *carpet =
          ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::CarpetBrush>(
              ctx.brush)) {
    return planAlignedSurface(ctx, *carpet, cursorPos, selectionMask);
  }
  if (const auto *table =
          ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::TableBrush>(
              ctx.brush)) {
    return planAlignedSurface(ctx, *table, cursorPos, selectionMask);
  }
  return {};
}

FillApplyResult CarpetTableFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, const FillPlan &plan) const {
  return applyTileDiffFillPlan(map, history,
                               "Bucket: " + plan.targetBrushName, plan);
}

FillApplyResult CarpetTableFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, FillPlan &&plan) const {
  const std::string opName = "Bucket: " + plan.targetBrushName;
  return applyTileDiffFillPlan(map, history, opName, std::move(plan));
}

bool WallDecorationFillStrategy::supports(
    const ::MapEditor::Brushes::IBrush &brush) const noexcept {
  return brush.getType() == ::MapEditor::Brushes::BrushType::WallDecoration;
}

FillPlan WallDecorationFillStrategy::plan(
    const FillContext &ctx, const Domain::Position &cursorPos,
    std::span<const Domain::Position> selectionMask) const {
  FillPlan out;
  out.eraseMode = ctx.eraseMode;
  if (!ctx.map || !ctx.brush || !ctx.registry) {
    return out;
  }
  const auto *decoBrush =
      ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::WallDecorationBrush>(
          ctx.brush);
  if (!decoBrush) {
    return out;
  }
  out.targetBrushName = decoBrush->getName();

  std::vector<Domain::Position> targets;
  if (!selectionMask.empty()) {
    out.selectionMasked = true;
    const auto normalized = normalizeSelectionMask(selectionMask);
    if (!isCursorInsideSelectionMask(cursorPos, normalized)) {
      return out;
    }
    for (const auto &p : normalized) {
      if (!withinMapBounds(*ctx.map, p.x, p.y, p.z)) {
        continue;
      }
      const auto *tile = ctx.map->getTile(p);
      if (!tile || !tileHasBaseWall(*tile, ctx.registry)) {
        continue;
      }
      if (targets.size() >= kMaxDecoFillTiles) {
        out.capped = true;
        break;
      }
      targets.push_back(p);
    }
  } else {
    targets = collectConnectedWallTiles(*ctx.map, ctx.registry, cursorPos,
                                        kMaxDecoFillTiles, kMaxDecoRadius,
                                        &out.capped);
  }

  if (targets.empty()) {
    return out;
  }

  uint32_t baseSeed = ctx.seed != 0u ? ctx.seed : Utils::kFnvOffsetBasis;
  Utils::mixSeed(baseSeed, decoBrush->getName());
  ::MapEditor::Brushes::DrawContext drawCtx;
  drawCtx.brushRegistry = ctx.registry;
  drawCtx.brushSettings = ctx.brushSettings;
  drawCtx.clientData = ctx.clientData;
  drawCtx.ownerBrushId = ctx.registry->getBrushId(decoBrush);

  for (const auto &pos : targets) {
    const auto *before = ctx.map->getTile(pos);
    if (!before) {
      continue;
    }
    uint32_t tileSeed = baseSeed;
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(pos.x));
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(pos.y));
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(pos.z));
    std::mt19937 tileRng(tileSeed);
    drawCtx.rng = &tileRng;

    auto after = before->clone();
    const bool changed = ctx.eraseMode ? decoBrush->removeFromTile(*after)
                                       : decoBrush->applyToTile(*after, drawCtx);
    if (changed && !before->hasSameState(after.get())) {
      out.diffs.push_back({.position = pos, .after = std::move(after)});
      out.affectedPositions.push_back(pos);
    }
  }

  out.valid = !out.diffs.empty();
  if (out.valid && out.capped) {
    out.capWarning =
        "Wall decoration fill stopped at the safety limit (4,096 tiles / 256-tile radius).";
  }
  return out;
}

FillApplyResult WallDecorationFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, const FillPlan &plan) const {
  return applyTileDiffFillPlan(map, history,
                               "Wall Deco Fill: " + plan.targetBrushName, plan);
}

FillApplyResult WallDecorationFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, FillPlan &&plan) const {
  const std::string opName = "Wall Deco Fill: " + plan.targetBrushName;
  return applyTileDiffFillPlan(map, history, opName, std::move(plan));
}

} // namespace MapEditor::Services::Map::Fill
