#include "AutoborderResolvers.h"
#include "AutoborderEngine.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Core/BrushId.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/BrushSettingsService.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <random>
#include <span>

namespace MapEditor::Services::Autoborder {

namespace {

const Brushes::GroundBrush *
findNeighborGroundBrush(const Domain::ChunkedMap &map,
                        const Brushes::BrushRegistry &registry,
                        const Domain::Position &pos, bool requireOptional) {
  const Brushes::GroundBrush *fallback = nullptr;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0) {
        continue;
      }
      const auto *neighbor = map.getTile(pos.x + dx, pos.y + dy, pos.z);
      if (!neighbor) {
        continue;
      }
      const auto *gb =
          Brushes::GroundBrush::resolveGroundBrush(registry, *neighbor);
      if (!gb) {
        continue;
      }
      if (gb->hasOptionalBorderRule()) {
        return gb;
      }
      if (!requireOptional && !fallback) {
        fallback = gb;
      }
    }
  }
  return requireOptional ? nullptr : fallback;
}

[[nodiscard]] bool
hasOptionalBorderItems(const Domain::Tile &tile,
                       const Brushes::BrushRegistry *registry) {
  if (!registry) {
    return false;
  }
  if (const auto *ground = tile.getGround();
      Brushes::GroundBrush::isStandaloneGroundBorder(*registry, ground) &&
      registry->isOptionalBorderItem(
          static_cast<uint16_t>(ground->getServerId()))) {
    return true;
  }
  for (const auto &item : tile.getItems()) {
    if (item && registry->isOptionalBorderItem(
                    static_cast<uint16_t>(item->getServerId()))) {
      return true;
    }
  }
  return false;
}

bool removeOptionalBorderItems(Domain::Tile &tile,
                               const Brushes::BrushRegistry *registry) {
  if (!registry) {
    return false;
  }
  bool removed = false;
  if (const auto *ground = tile.getGround();
      Brushes::GroundBrush::isStandaloneGroundBorder(*registry, ground) &&
      registry->isOptionalBorderItem(
          static_cast<uint16_t>(ground->getServerId()))) {
    tile.removeGround();
    tile.setGroundBrushId(Core::InvalidBrushId);
    removed = true;
  }
  if (tile.removeItemsIf([registry](const Domain::Item *item) {
        return item && registry->isOptionalBorderItem(
                           static_cast<uint16_t>(item->getServerId()));
      }) > 0) {
    removed = true;
  }
  return removed;
}

class WallDecorationResolver final : public AutoborderResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return intent.brush &&
           intent.brush->getType() == Brushes::BrushType::WallDecoration;
  }

  [[nodiscard]] std::vector<Domain::Position>
  expandAffectedPositions(const Domain::ChunkedMap & /*sourceMap*/,
                          const PlacementIntent &intent) const override {
    return Utils::dedupeAndSortPositions(intent.positions);
  }

  void applyAndResolve(
      Domain::ChunkedMap &scratchMap, const Domain::ChunkedMap &sourceMap,
      const PlacementIntent &intent,
      const std::vector<Domain::Position> & /*affected*/, uint32_t baseSeed,
      std::vector<Domain::Position> *appliedOut = nullptr) const override {
    const auto *decoBrush =
        Brushes::asBrush<Brushes::WallDecorationBrush>(intent.brush);
    if (!decoBrush) {
      return;
    }

    for (const auto &pos : intent.positions) {
      auto *tile = getOrCloneTile(scratchMap, sourceMap, pos);
      if (!tile) {
        continue;
      }
      if (intent.mode == PlacementMode::Draw) {
        std::mt19937 tileRng(AutoborderEngine::makeWorldTileSeed(baseSeed, pos));
        Brushes::DrawContext tileCtx = intent.context;
        tileCtx.rng = &tileRng;
        if (decoBrush->applyToTile(*tile, tileCtx) && appliedOut) {
          appliedOut->push_back(pos);
        }
      } else {
        decoBrush->removeFromTile(*tile);
      }
    }
  }
};

class OptionalBorderResolver final : public AutoborderResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return intent.brush &&
           intent.brush->getType() == Brushes::BrushType::OptionalBorder;
  }

  [[nodiscard]] std::vector<Domain::Position>
  expandAffectedPositions(const Domain::ChunkedMap & /*sourceMap*/,
                          const PlacementIntent &intent) const override {
    return Utils::dedupeAndSortPositions(intent.positions);
  }

  void applyAndResolve(
      Domain::ChunkedMap &scratchMap, const Domain::ChunkedMap &sourceMap,
      const PlacementIntent &intent,
      const std::vector<Domain::Position> & /*affected*/, uint32_t baseSeed,
      std::vector<Domain::Position> *appliedOut = nullptr) const override {
    const auto *optBrush =
        Brushes::asBrush<Brushes::OptionalBorderBrush>(intent.brush);
    if (!optBrush) {
      return;
    }
    const auto *registry = intent.context.brushRegistry
                               ? intent.context.brushRegistry
                               : optBrush->getBrushRegistry();

    std::vector<Domain::Position> touchedPositions;
    touchedPositions.reserve(intent.positions.size());

    for (const auto &pos : intent.positions) {
      if (intent.mode == PlacementMode::Draw) {
        if (!optBrush->canDraw(sourceMap, pos, intent.context.forcePlace)) {
          continue;
        }
        if (auto *tile = scratchMap.getOrCreateTile(pos)) {
          optBrush->applyToTile(*tile, intent.context.ownerBrushId);
          touchedPositions.push_back(pos);
          if (appliedOut) {
            appliedOut->push_back(pos);
          }
        }
        continue;
      }

      const auto *srcTile = sourceMap.getTile(pos);
      if (!srcTile) {
        continue;
      }
      const bool hadOptionalFlag = srcTile->hasOptionalBorder();
      const bool hasSolidGround =
          registry ? Brushes::GroundBrush::hasEffectiveGround(*registry,
                                                              *srcTile)
                   : srcTile->hasGround();
      const bool hasOrphanItems =
          !hadOptionalFlag && !hasSolidGround &&
          hasOptionalBorderItems(*srcTile, registry);
      if (!hadOptionalFlag && !hasOrphanItems) {
        continue;
      }

      if (auto *tile = getOrCloneTile(scratchMap, sourceMap, pos)) {
        if (hadOptionalFlag) {
          optBrush->removeFromTile(*tile);
        }
        touchedPositions.push_back(pos);
      }
    }

    if (!registry || touchedPositions.empty()) {
      return;
    }

    const auto targets =
        Utils::dedupeAndSortPositions(std::move(touchedPositions));
    for (const auto &pos : targets) {
      const auto *tile = scratchMap.getTile(pos);
      const Brushes::GroundBrush *gb =
          (tile && tile->hasGround())
              ? Brushes::GroundBrush::resolveGroundBrush(*registry, *tile)
              : nullptr;
      if (!gb) {
        gb = findNeighborGroundBrush(scratchMap, *registry, pos, true);
      }
      if (!gb && tile && tile->hasOptionalBorder()) {
        gb = findNeighborGroundBrush(scratchMap, *registry, pos, false);
      }
      if (gb) {
        std::mt19937 tileRng(AutoborderEngine::makeWorldTileSeed(baseSeed, pos));
        Brushes::DrawContext tileCtx = intent.context;
        tileCtx.rng = &tileRng;
        rebuildGroundPreservingMetadata(scratchMap, sourceMap, pos, *gb,
                                        tileCtx);
      } else if (auto *mutTile = scratchMap.getTile(pos)) {
        if (removeOptionalBorderItems(*mutTile, registry) ||
            mutTile->hasOptionalBorder()) {
          mutTile->setOptionalBorder(false);
          mutTile->setOptionalBorderBrushId(Core::InvalidBrushId);
          mutTile->markDirty();
        }
        if (Domain::canPruneEmptyTile(sourceMap, *mutTile)) {
          scratchMap.removeTile(pos);
        }
      }
    }
  }
};

class EraserResolver final : public AutoborderResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return intent.brush &&
           intent.brush->getType() == Brushes::BrushType::Eraser;
  }

  [[nodiscard]] std::vector<Domain::Position>
  expandAffectedPositions(const Domain::ChunkedMap &sourceMap,
                          const PlacementIntent &intent) const override {
    auto affected = expandByOne(intent.positions);
    const bool carpetStackMode =
        intent.context.brushSettings &&
        intent.context.brushSettings->getCarpetStackMode();
    if (!carpetStackMode) {
      Brushes::expandCarpetStraightRunsForTiles(
          sourceMap, intent.context.brushRegistry, intent.positions, nullptr,
          true, affected);
    }
    Brushes::expandBorderStraightRunsForTiles(
        sourceMap, intent.context.brushRegistry, intent.positions, nullptr,
        true, affected);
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
    (void)appliedOut;
    const auto *eraserBrush =
        Brushes::asBrush<Brushes::EraserBrush>(intent.brush);
    if (!eraserBrush) {
      return;
    }

    bool erasedAny = false;
    const bool superUndraw = (intent.mode == PlacementMode::Erase);
    for (const auto &pos : intent.positions) {
      if (auto *tile = getOrCloneTile(scratchMap, sourceMap, pos)) {
        if (eraserBrush->applyErase(*tile, intent.context, superUndraw)) {
          erasedAny = true;
        }
      }
    }

    if (!erasedAny) {
      return;
    }

    const auto *registry = intent.context.brushRegistry;
    if (intent.skipAutoborderRebuild || !registry) {
      for (const auto &pos : affected) {
        if (auto *after = scratchMap.getTile(pos);
            after && Domain::canPruneEmptyTile(sourceMap, *after)) {
          scratchMap.removeTile(pos);
        }
      }
      return;
    }

    const bool carpetStackMode =
        intent.context.brushSettings &&
        intent.context.brushSettings->getCarpetStackMode();
    std::vector<const Brushes::BorderBrush *> borders;
    for (const auto &pos : affected) {
      if (const auto *tile = scratchMap.getTile(pos)) {
        Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::BorderBrush>(
            *tile, *registry, Brushes::BrushType::Border, nullptr, borders);
      }
    }
    for (const auto *bb : borders) {
      bb->rebuildTilesSimultaneous(scratchMap, affected, nullptr,
                                   &intent.context, {},
                                   &AutoborderEngine::makeWorldTileSeed,
                                   baseSeed);
    }

    std::vector<const Brushes::WallBrush *> walls;
    std::vector<const Brushes::TableBrush *> tables;
    std::vector<const Brushes::CarpetBrush *> carpets;

    for (const auto &pos : affected) {
      const auto *tile = scratchMap.getTile(pos);
      walls.clear();
      tables.clear();
      carpets.clear();

      if (tile) {
        Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::WallBrush>(
            *tile, *registry, Brushes::BrushType::Wall, nullptr, walls);
        Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::TableBrush>(
            *tile, *registry, Brushes::BrushType::Table, nullptr, tables);
        if (!carpetStackMode) {
          Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::CarpetBrush>(
              *tile, *registry, Brushes::BrushType::Carpet, nullptr, carpets);
        }
      }

      std::mt19937 tileRng(AutoborderEngine::makeWorldTileSeed(baseSeed, pos));
      Brushes::DrawContext tileCtx = intent.context;
      tileCtx.rng = &tileRng;

      for (const auto *wb : walls) {
        wb->rebuildTile(scratchMap, pos, &tileRng);
      }
      for (const auto *tb : tables) {
        tb->rebuildTile(scratchMap, pos, &tileRng, &tileCtx);
      }
      for (const auto *cb : carpets) {
        cb->rebuildTile(scratchMap, pos, &tileRng, &tileCtx);
      }

      const auto *afterStructures = scratchMap.getTile(pos);
      const Brushes::GroundBrush *gb =
          (afterStructures &&
           Brushes::GroundBrush::hasEffectiveGround(*registry, *afterStructures))
              ? Brushes::GroundBrush::resolveGroundBrush(*registry,
                                                         *afterStructures)
              : findNeighborGroundBrush(scratchMap, *registry, pos, false);
      if (gb) {
        rebuildGroundPreservingMetadata(scratchMap, sourceMap, pos, *gb,
                                        tileCtx);
      } else if (auto *mutTile = scratchMap.getTile(pos);
                 mutTile &&
                 Brushes::GroundBrush::isStandaloneGroundBorder(
                     *registry, mutTile->getGround())) {
        // Super-erasing the last adjacent ground tile leaves a standalone void
        // border orphaned in ground_; clear it so the tile can be pruned.
        mutTile->removeGround();
        mutTile->setGroundBrushId(Core::InvalidBrushId);
        mutTile->setOptionalBorder(false);
        mutTile->setOptionalBorderBrushId(Core::InvalidBrushId);
        mutTile->markDirty();
      }

      if (auto *after = scratchMap.getTile(pos);
          after && Domain::canPruneEmptyTile(sourceMap, *after)) {
        scratchMap.removeTile(pos);
      }
    }
  }
};

} // namespace

std::vector<Domain::Position> AutoborderResolver::expandReadPositions(
    const PlacementIntent & /*intent*/,
    const std::vector<Domain::Position> &affected) const {
  return expandByOne(affected);
}

void extractSortedPositions(const Domain::ChunkTileMask &mask,
                            std::vector<Domain::Position> &out) {
  out.clear();
  if (mask.empty()) {
    return;
  }
  out.reserve(mask.tileCount());
  mask.forEachPosition([&out](const Domain::Position &pos) {
    out.push_back(pos);
  });
  std::sort(out.begin(), out.end());
}

std::vector<Domain::Position>
expandByOne(std::span<const Domain::Position> centers) {
  if (centers.empty()) {
    return {};
  }
  Domain::ChunkTileMask inputMask;
  for (const auto &center : centers) {
    (void)inputMask.set(center);
  }
  Domain::ChunkTileMask dilated;
  inputMask.dilate3x3(dilated);
  std::vector<Domain::Position> positions;
  extractSortedPositions(dilated, positions);
  return positions;
}

Domain::Tile *getOrCloneTile(Domain::ChunkedMap &scratchMap,
                             const Domain::ChunkedMap &sourceMap,
                             const Domain::Position &pos) {
  if (auto *tile = scratchMap.getTile(pos)) {
    return tile;
  }
  if (const auto *sourceTile = sourceMap.getTile(pos)) {
    scratchMap.setTile(pos, sourceTile->clone());
    return scratchMap.getTile(pos);
  }
  return nullptr;
}

void rebuildGroundPreservingMetadata(
    Domain::ChunkedMap &scratchMap, const Domain::ChunkedMap &sourceMap,
    const Domain::Position &pos, const Brushes::GroundBrush &groundBrush,
    const Brushes::DrawContext &ctx) {
  const bool existedBefore = (scratchMap.getTile(pos) != nullptr);
  groundBrush.rebuildTile(scratchMap, pos, ctx);
  if (existedBefore && scratchMap.getTile(pos) == nullptr &&
      sourceMap.getTile(pos) != nullptr &&
      Domain::hasMapMetadataAt(sourceMap, pos)) {
    scratchMap.getOrCreateTile(pos);
  }
}

std::unique_ptr<AutoborderResolver> createWallDecorationResolver() {
  return std::make_unique<WallDecorationResolver>();
}

std::unique_ptr<AutoborderResolver> createOptionalBorderResolver() {
  return std::make_unique<OptionalBorderResolver>();
}

std::unique_ptr<AutoborderResolver> createEraserResolver() {
  return std::make_unique<EraserResolver>();
}

} // namespace MapEditor::Services::Autoborder
