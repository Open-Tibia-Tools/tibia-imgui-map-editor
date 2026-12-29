#include "AutoborderResolvers.h"
#include "AutoborderEngine.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Helpers/AlignedRunHelpers.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/Autoborder/StructureBarrierFilter.h"
#include "Services/BrushSettingsService.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <random>
#include <vector>

namespace MapEditor::Services::Autoborder {

namespace Brushes = ::MapEditor::Brushes;

namespace {

template <typename T>
void appendUniquePtr(std::vector<const T *> &out, const T *ptr) {
  if (ptr && std::find(out.begin(), out.end(), ptr) == out.end()) {
    out.push_back(ptr);
  }
}

void expandStraightRunsInScope(std::span<const Domain::Position> sortedScope,
                               std::vector<Domain::Position> &affected) {
  if (affected.empty() || sortedScope.empty()) {
    return;
  }
  auto inScope = [sortedScope](const Domain::Position &p) noexcept -> bool {
    return std::binary_search(sortedScope.begin(), sortedScope.end(), p);
  };
  auto scopeMask = [&inScope](const Domain::Position &p) noexcept -> uint8_t {
    uint8_t mask = 0;
    for (const auto &[dx, dy, bit] : Brushes::Helpers::kAlignedNeighborOffsets) {
      if (inScope(Domain::Position{p.x + dx, p.y + dy, p.z})) {
        mask |= static_cast<uint8_t>(bit);
      }
    }
    return mask;
  };
  Brushes::Helpers::expandStraightRunPositions(affected, inScope, scopeMask);
}

class CarpetResolver final : public AutoborderResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return Brushes::isBrush<Brushes::CarpetBrush>(intent.brush);
  }

  [[nodiscard]] std::vector<Domain::Position>
  expandAffectedPositions(const Domain::ChunkedMap &sourceMap,
                          const PlacementIntent &intent) const override {
    const auto *carpetBrush =
        Brushes::asBrush<Brushes::CarpetBrush>(intent.brush);
    if (!carpetBrush) {
      return {};
    }
    if (resolveCarpetStackMode(intent)) {
      return Utils::dedupeAndSortPositions(intent.positions);
    }

    auto affected = expandByOne(intent.positions);
    const bool eraseLike =
        intent.context.brushSettings &&
        intent.context.brushSettings->getCarpetBrushEraseLike();
    const bool touchesForeign =
        (intent.mode == PlacementMode::Draw) ||
        (intent.mode == PlacementMode::Erase && !eraseLike);
    Brushes::expandCarpetStraightRunsForTiles(
        sourceMap, intent.context.brushRegistry, intent.positions, carpetBrush,
        touchesForeign, affected);
    return affected;
  }

  [[nodiscard]] std::vector<Domain::Position>
  expandReadPositions(
      const PlacementIntent &intent,
      const std::vector<Domain::Position> &affected) const override {
    return resolveCarpetStackMode(intent) ? affected
                                          : expandByOne(expandByOne(affected));
  }

  void applyAndResolve(
      Domain::ChunkedMap &scratchMap, const Domain::ChunkedMap &sourceMap,
      const PlacementIntent &intent,
      const std::vector<Domain::Position> &affected, uint32_t baseSeed,
      std::vector<Domain::Position> *appliedOut = nullptr) const override {
    const auto *carpetBrush =
        Brushes::asBrush<Brushes::CarpetBrush>(intent.brush);
    if (!carpetBrush) {
      return;
    }

    const auto *registry = intent.context.brushRegistry;
    const bool eraseLike =
        intent.context.brushSettings &&
        intent.context.brushSettings->getCarpetBrushEraseLike();
    const bool stackMode = resolveCarpetStackMode(intent);

    bool mutatedAny = false;
    std::vector<const Brushes::CarpetBrush *> touchedForeignCarpets;
    std::vector<const Brushes::CarpetBrush *> tileForeign;

    for (const auto &pos : intent.positions) {
      if (intent.mode == PlacementMode::Draw) {
        if (!carpetBrush->canDraw(sourceMap, pos)) {
          continue;
        }
        const bool existedBefore = (scratchMap.getTile(pos) != nullptr);
        if (auto *tile = scratchMap.getOrCreateTile(pos)) {
          tileForeign.clear();
          if (existedBefore && !stackMode && registry) {
            Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::CarpetBrush>(
                *tile, *registry, Brushes::BrushType::Carpet, carpetBrush,
                tileForeign);
          }
          std::mt19937 tileRng(
              AutoborderEngine::makeWorldTileSeed(baseSeed, pos));
          Brushes::DrawContext tileCtx = intent.context;
          tileCtx.rng = &tileRng;
          const bool placed =
              stackMode ? carpetBrush->placeStackedTile(*tile, tileCtx)
                        : carpetBrush->placeCenterTile(*tile, tileCtx);
          if (placed) {
            mutatedAny = true;
            for (const auto *cb : tileForeign) {
              appendUniquePtr(touchedForeignCarpets, cb);
            }
            if (appliedOut) {
              appliedOut->push_back(pos);
            }
          } else if (!existedBefore &&
                     Domain::canPruneEmptyTile(sourceMap, *tile)) {
            scratchMap.removeTile(pos);
          }
        }
        continue;
      }

      if (auto *tile = getOrCloneTile(scratchMap, sourceMap, pos)) {
        if (stackMode) {
          if (carpetBrush->eraseTopmostFromTile(*tile, eraseLike)) {
            mutatedAny = true;
            if (Domain::canPruneEmptyTile(sourceMap, *tile)) {
              scratchMap.removeTile(pos);
            }
          }
          continue;
        }
        tileForeign.clear();
        if (!eraseLike && registry) {
          Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::CarpetBrush>(
              *tile, *registry, Brushes::BrushType::Carpet, carpetBrush,
              tileForeign);
        }
        if (carpetBrush->eraseForContext(*tile, intent.context)) {
          mutatedAny = true;
          for (const auto *cb : tileForeign) {
            appendUniquePtr(touchedForeignCarpets, cb);
          }
          if (Domain::canPruneEmptyTile(sourceMap, *tile)) {
            scratchMap.removeTile(pos);
          }
        }
      }
    }

    if (!mutatedAny || intent.skipAutoborderRebuild) {
      return;
    }

    if (stackMode) {
      if (intent.mode == PlacementMode::Erase) {
        return;
      }
      const auto &scope =
          !intent.stackScope.empty() ? intent.stackScope : affected;
      for (const auto &pos : affected) {
        std::mt19937 tileRng(AutoborderEngine::makeWorldTileSeed(baseSeed, pos));
        Brushes::DrawContext tileCtx = intent.context;
        tileCtx.rng = &tileRng;
        carpetBrush->rebuildStackedTile(scratchMap, pos, scope, &tileRng,
                                        &tileCtx);
      }
      return;
    }

    std::vector<const Brushes::CarpetBrush *> carpets;
    carpets.reserve(1 + touchedForeignCarpets.size());
    carpets.push_back(carpetBrush);
    for (const auto *cb : touchedForeignCarpets) {
      appendUniquePtr(carpets, cb);
    }

    for (const auto &pos : affected) {
      std::mt19937 tileRng(AutoborderEngine::makeWorldTileSeed(baseSeed, pos));
      Brushes::DrawContext tileCtx = intent.context;
      tileCtx.rng = &tileRng;
      for (const auto *cb : carpets) {
        cb->rebuildTile(scratchMap, pos, &tileRng, &tileCtx);
      }
    }
  }
};

class TableResolver final : public AutoborderResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return Brushes::isBrush<Brushes::TableBrush>(intent.brush);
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
    const auto *tableBrush =
        Brushes::asBrush<Brushes::TableBrush>(intent.brush);
    if (!tableBrush) {
      return;
    }

    const auto *registry = intent.context.brushRegistry;
    const bool isAltReplace =
        intent.mode == PlacementMode::Draw &&
        (intent.context.modifiers & Brushes::Modifiers::Alt) != 0u;

    bool mutatedAny = false;
    std::vector<const Brushes::TableBrush *> touchedForeignTables;
    std::vector<const Brushes::TableBrush *> tileForeign;

    for (const auto &pos : intent.positions) {
      if (intent.mode == PlacementMode::Draw) {
        if (!tableBrush->canDraw(sourceMap, pos)) {
          continue;
        }
        const bool existedBefore = (scratchMap.getTile(pos) != nullptr);
        if (auto *tile = scratchMap.getOrCreateTile(pos)) {
          tileForeign.clear();
          if (existedBefore && isAltReplace && registry) {
            Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::TableBrush>(
                *tile, *registry, Brushes::BrushType::Table, tableBrush,
                tileForeign);
          }
          std::mt19937 tileRng(
              AutoborderEngine::makeWorldTileSeed(baseSeed, pos));
          Brushes::DrawContext tileCtx = intent.context;
          tileCtx.rng = &tileRng;
          if (tableBrush->placeAloneTile(*tile, tileCtx)) {
            mutatedAny = true;
            for (const auto *tb : tileForeign) {
              appendUniquePtr(touchedForeignTables, tb);
            }
            if (appliedOut) {
              appliedOut->push_back(pos);
            }
          } else if (!existedBefore &&
                     Domain::canPruneEmptyTile(sourceMap, *tile)) {
            scratchMap.removeTile(pos);
          }
        }
        continue;
      }

      if (auto *tile = getOrCloneTile(scratchMap, sourceMap, pos)) {
        if (tableBrush->eraseFromTile(*tile)) {
          mutatedAny = true;
          if (Domain::canPruneEmptyTile(sourceMap, *tile)) {
            scratchMap.removeTile(pos);
          }
        }
      }
    }

    if (!mutatedAny || intent.skipAutoborderRebuild) {
      return;
    }

    std::vector<const Brushes::TableBrush *> tables;
    tables.reserve(1 + touchedForeignTables.size());
    tables.push_back(tableBrush);
    for (const auto *tb : touchedForeignTables) {
      appendUniquePtr(tables, tb);
    }

    for (const auto &pos : affected) {
      std::mt19937 tileRng(AutoborderEngine::makeWorldTileSeed(baseSeed, pos));
      Brushes::DrawContext tileCtx = intent.context;
      tileCtx.rng = &tileRng;
      for (const auto *tb : tables) {
        tb->rebuildTile(scratchMap, pos, &tileRng, &tileCtx);
      }
    }
  }
};

class BorderResolver final : public AutoborderResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return Brushes::isBrush<Brushes::BorderBrush>(intent.brush);
  }

  [[nodiscard]] std::vector<Domain::Position>
  expandAffectedPositions(const Domain::ChunkedMap &sourceMap,
                          const PlacementIntent &intent) const override {
    const auto *borderBrush =
        Brushes::asBrush<Brushes::BorderBrush>(intent.brush);
    if (!borderBrush) {
      return {};
    }

    auto affected = expandByOne(intent.positions);
    const bool touchesForeign =
        intent.mode == PlacementMode::Draw &&
        Brushes::BorderBrush::isReplaceMode(intent.context);
    Brushes::expandBorderStraightRunsForTiles(
        sourceMap, intent.context.brushRegistry, intent.positions, borderBrush,
        touchesForeign, affected);
    return affected;
  }

  [[nodiscard]] std::vector<Domain::Position>
  expandReadPositions(
      const PlacementIntent & /*intent*/,
      const std::vector<Domain::Position> &affected) const override {
    return expandByOne(expandByOne(affected));
  }

  void applyAndResolve(
      Domain::ChunkedMap &scratchMap, const Domain::ChunkedMap &sourceMap,
      const PlacementIntent &intent,
      const std::vector<Domain::Position> &affected, uint32_t baseSeed,
      std::vector<Domain::Position> *appliedOut = nullptr) const override {
    const auto *borderBrush =
        Brushes::asBrush<Brushes::BorderBrush>(intent.brush);
    if (!borderBrush) {
      return;
    }

    const auto *registry = intent.context.brushRegistry;
    const bool isReplace =
        intent.mode == PlacementMode::Draw &&
        Brushes::BorderBrush::isReplaceMode(intent.context);

    std::vector<Domain::Position> virtualPresence;
    if (intent.mode == PlacementMode::Draw) {
      virtualPresence.reserve(intent.stackScope.size() +
                              intent.positions.size());
      virtualPresence.insert(virtualPresence.end(), intent.stackScope.begin(),
                             intent.stackScope.end());
      for (const auto &pos : intent.positions) {
        if (borderBrush->canDraw(sourceMap, pos)) {
          virtualPresence.push_back(pos);
        }
      }
      virtualPresence =
          Utils::dedupeAndSortPositions(std::move(virtualPresence));
    }

    bool mutatedAny = false;
    std::vector<const Brushes::BorderBrush *> touchedForeignBorders;
    std::vector<const Brushes::BorderBrush *> tileForeign;

    for (const auto &pos : intent.positions) {
      if (intent.mode == PlacementMode::Draw) {
        if (!borderBrush->canDraw(sourceMap, pos)) {
          continue;
        }
        if (!intent.skipAutoborderRebuild &&
            borderBrush->isHollowAt(scratchMap, pos, virtualPresence)) {
          if (auto *tile = scratchMap.getTile(pos);
              tile && borderBrush->eraseFromTile(*tile)) {
            mutatedAny = true;
            if (Domain::canPruneEmptyTile(sourceMap, *tile)) {
              scratchMap.removeTile(pos);
            }
          }
          continue;
        }
        const bool existedBefore = (scratchMap.getTile(pos) != nullptr);
        if (auto *tile = scratchMap.getOrCreateTile(pos)) {
          tileForeign.clear();
          if (existedBefore && isReplace && registry) {
            Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::BorderBrush>(
                *tile, *registry, Brushes::BrushType::Border, borderBrush,
                tileForeign);
          }
          std::mt19937 tileRng(
              AutoborderEngine::makeWorldTileSeed(baseSeed, pos));
          Brushes::DrawContext tileCtx = intent.context;
          tileCtx.rng = &tileRng;
          if (borderBrush->placeTile(*tile, tileCtx)) {
            mutatedAny = true;
            for (const auto *bb : tileForeign) {
              appendUniquePtr(touchedForeignBorders, bb);
            }
            if (appliedOut) {
              appliedOut->push_back(pos);
            }
          } else if (!existedBefore &&
                     Domain::canPruneEmptyTile(sourceMap, *tile)) {
            scratchMap.removeTile(pos);
          }
        }
        continue;
      }

      if (auto *tile = getOrCloneTile(scratchMap, sourceMap, pos)) {
        if (borderBrush->eraseFromTile(*tile)) {
          mutatedAny = true;
          if (Domain::canPruneEmptyTile(sourceMap, *tile)) {
            scratchMap.removeTile(pos);
          }
        }
      }
    }

    if (!mutatedAny || intent.skipAutoborderRebuild) {
      return;
    }

    borderBrush->rebuildTilesSimultaneous(
        scratchMap, affected, nullptr, &intent.context, virtualPresence,
        &AutoborderEngine::makeWorldTileSeed, baseSeed);
    for (const auto *bb : touchedForeignBorders) {
      bb->rebuildTilesSimultaneous(scratchMap, affected, nullptr,
                                   &intent.context, {},
                                   &AutoborderEngine::makeWorldTileSeed,
                                   baseSeed);
    }
    for (const auto &pos : affected) {
      if (const auto *tile = scratchMap.getTile(pos);
          tile && Domain::canPruneEmptyTile(sourceMap, *tile)) {
        scratchMap.removeTile(pos);
      }
    }
  }
};

} // namespace

bool resolveCarpetStackMode(const PlacementIntent &intent) noexcept {
  if (intent.mode == PlacementMode::Draw) {
    return Brushes::CarpetBrush::isEffectiveStackMode(intent.context);
  }
  return intent.context.brushSettings &&
         intent.context.brushSettings->getCarpetStackMode();
}

std::vector<Domain::Position> computeCarpetStackAffected(
    const Domain::ChunkedMap &map, PlacementIntent &localIntent,
    const Domain::Position &anchor, bool applyProtection) {
  if (localIntent.mode == PlacementMode::Erase) {
    return Utils::dedupeAndSortPositions(localIntent.positions);
  }

  std::vector<Domain::Position> effectiveScope =
      !localIntent.stackScope.empty() ? localIntent.stackScope
                                      : localIntent.positions;
  if (!localIntent.skipStructureFilter && applyProtection) {
    effectiveScope = filterProtectedPositions(
        map, localIntent.brush, anchor, effectiveScope, localIntent.context,
        localIntent.context.protectWalls, localIntent.context.protectMountains);
  }
  effectiveScope.insert(effectiveScope.end(), localIntent.positions.begin(),
                        localIntent.positions.end());
  effectiveScope = Utils::dedupeAndSortPositions(std::move(effectiveScope));
  if (effectiveScope.empty()) {
    return {};
  }
  localIntent.stackScope = effectiveScope;

  const auto neighbors = expandByOne(localIntent.positions);
  std::vector<Domain::Position> affected;
  affected.reserve(neighbors.size());
  for (const auto &pos : neighbors) {
    if (std::binary_search(effectiveScope.begin(), effectiveScope.end(), pos)) {
      affected.push_back(pos);
    }
  }
  expandStraightRunsInScope(effectiveScope, affected);
  return affected;
}

std::unique_ptr<AutoborderResolver> createCarpetResolver() {
  return std::make_unique<CarpetResolver>();
}

std::unique_ptr<AutoborderResolver> createTableResolver() {
  return std::make_unique<TableResolver>();
}

std::unique_ptr<AutoborderResolver> createBorderResolver() {
  return std::make_unique<BorderResolver>();
}

} // namespace MapEditor::Services::Autoborder
