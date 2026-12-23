#include "AutoborderResolvers.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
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

void collectNonPrunablePositions(const Domain::ChunkedMap &sourceMap,
                                 std::span<const Domain::Position> centers,
                                 std::vector<Domain::Position> &out,
                                 bool expandNeighbors = true) {
  out.clear();
  const auto candidates =
      expandNeighbors
          ? expandByOne(centers)
          : Utils::dedupeAndSortPositions(
                std::vector<Domain::Position>(centers.begin(), centers.end()));
  for (const auto &pos : candidates) {
    if (sourceMap.getTile(pos) != nullptr &&
        Domain::hasMapMetadataAt(sourceMap, pos)) {
      out.push_back(pos);
    }
  }
}

[[nodiscard]] bool
hasOptionalBorderItems(const Domain::Tile &tile,
                       const Brushes::BrushRegistry *registry) {
  if (!registry) {
    return false;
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
  return tile.removeItemsIf([registry](const Domain::Item *item) {
           return item && registry->isOptionalBorderItem(
                              static_cast<uint16_t>(item->getServerId()));
         }) > 0;
}

bool containsPosition(const std::vector<Domain::Position> &positions,
                      const Domain::Position &pos) noexcept {
  return std::find(positions.begin(), positions.end(), pos) != positions.end();
}

struct VectorClearGuard {
  std::vector<Domain::Position> &vec;
  ~VectorClearGuard() { vec.clear(); }
};

class WallDecorationResolver final : public AutoborderResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return intent.brush &&
           intent.brush->getType() == Brushes::BrushType::WallDecoration;
  }

  [[nodiscard]] std::vector<Domain::Position>
  expandAffectedPositions(const PlacementIntent &intent) const override {
    return Utils::dedupeAndSortPositions(intent.positions);
  }

  void applyIntent(Domain::ChunkedMap &scratchMap,
                   const Domain::ChunkedMap &sourceMap,
                   const PlacementIntent &intent,
                   std::vector<Domain::Position> *appliedOut = nullptr) const override {
    const auto *decoBrush =
        dynamic_cast<const Brushes::WallDecorationBrush *>(intent.brush);
    if (!decoBrush) {
      return;
    }

    for (const auto &pos : intent.positions) {
      auto *tile = getOrCloneTile(scratchMap, sourceMap, pos);
      if (!tile) {
        continue;
      }
      if (intent.mode == PlacementMode::Draw) {
        if (decoBrush->applyToTile(*tile, intent.context) && appliedOut) {
          appliedOut->push_back(pos);
        }
      } else {
        decoBrush->removeFromTile(*tile);
      }
    }
  }

  void resolve(Domain::ChunkedMap & /*scratchMap*/,
               const PlacementIntent & /*intent*/,
               const std::vector<Domain::Position> & /*affected*/) const override {}
};

class OptionalBorderResolver final : public AutoborderResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return intent.brush &&
           intent.brush->getType() == Brushes::BrushType::OptionalBorder;
  }

  [[nodiscard]] std::vector<Domain::Position>
  expandAffectedPositions(const PlacementIntent &intent) const override {
    return Utils::dedupeAndSortPositions(intent.positions);
  }

  void applyIntent(Domain::ChunkedMap &scratchMap,
                   const Domain::ChunkedMap &sourceMap,
                   const PlacementIntent &intent,
                   std::vector<Domain::Position> *appliedOut = nullptr) const override {
    collectNonPrunablePositions(sourceMap, intent.positions,
                                nonPrunablePositions_, false);
    touchedPositions_.clear();
    const auto *optBrush =
        dynamic_cast<const Brushes::OptionalBorderBrush *>(intent.brush);
    if (!optBrush) {
      return;
    }
    const auto *registry = intent.context.brushRegistry
                               ? intent.context.brushRegistry
                               : optBrush->getBrushRegistry();

    for (const auto &pos : intent.positions) {
      if (intent.mode == PlacementMode::Draw) {
        if (!optBrush->canDraw(sourceMap, pos, intent.context.forcePlace)) {
          continue;
        }
        if (auto *tile = scratchMap.getOrCreateTile(pos)) {
          optBrush->applyToTile(*tile, intent.context.ownerBrushId);
          touchedPositions_.push_back(pos);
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
      const bool hasOrphanItems =
          !hadOptionalFlag && !srcTile->hasGround() &&
          hasOptionalBorderItems(*srcTile, registry);
      if (!hadOptionalFlag && !hasOrphanItems) {
        continue;
      }

      if (auto *tile = getOrCloneTile(scratchMap, sourceMap, pos)) {
        if (hadOptionalFlag) {
          optBrush->removeFromTile(*tile);
        }
        touchedPositions_.push_back(pos);
      }
    }
  }

  void resolve(Domain::ChunkedMap &scratchMap, const PlacementIntent &intent,
               const std::vector<Domain::Position> & /*affected*/) const override {
    VectorClearGuard clearGuard{nonPrunablePositions_};
    VectorClearGuard touchedGuard{touchedPositions_};
    const auto *optBrush =
        dynamic_cast<const Brushes::OptionalBorderBrush *>(intent.brush);
    const auto *registry = intent.context.brushRegistry
                               ? intent.context.brushRegistry
                               : (optBrush ? optBrush->getBrushRegistry()
                                           : nullptr);
    if (!registry || touchedPositions_.empty()) {
      return;
    }

    const auto targets = Utils::dedupeAndSortPositions(touchedPositions_);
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
      const bool keepShell =
          tile != nullptr && containsPosition(nonPrunablePositions_, pos);
      if (gb) {
        gb->rebuildTile(scratchMap, pos, intent.context);
        if (keepShell && scratchMap.getTile(pos) == nullptr) {
          scratchMap.getOrCreateTile(pos);
        }
      } else if (auto *mutTile = scratchMap.getTile(pos)) {
        if (removeOptionalBorderItems(*mutTile, registry) ||
            mutTile->hasOptionalBorder()) {
          mutTile->setOptionalBorder(false);
          mutTile->setOptionalBorderBrushId(Brushes::InvalidBrushId);
          mutTile->markDirty();
        }
        if (!keepShell && Domain::canPruneEmptyTile(scratchMap, *mutTile)) {
          scratchMap.removeTile(pos);
        }
      }
    }
  }

private:
  mutable std::vector<Domain::Position> nonPrunablePositions_;
  mutable std::vector<Domain::Position> touchedPositions_;
};

class EraserResolver final : public AutoborderResolver {
public:
  [[nodiscard]] bool canResolve(const PlacementIntent &intent) const override {
    return intent.brush &&
           intent.brush->getType() == Brushes::BrushType::Eraser;
  }

  [[nodiscard]] std::vector<Domain::Position>
  expandAffectedPositions(const PlacementIntent &intent) const override {
    return expandByOne(intent.positions);
  }

  void applyIntent(Domain::ChunkedMap &scratchMap,
                   const Domain::ChunkedMap &sourceMap,
                   const PlacementIntent &intent,
                   std::vector<Domain::Position> *appliedOut = nullptr) const override {
    (void)appliedOut;
    collectNonPrunablePositions(sourceMap, intent.positions,
                                nonPrunablePositions_);
    const auto *eraserBrush =
        dynamic_cast<const Brushes::EraserBrush *>(intent.brush);
    if (!eraserBrush) {
      return;
    }

    const bool superUndraw = (intent.mode == PlacementMode::Erase);
    for (const auto &pos : intent.positions) {
      if (auto *tile = getOrCloneTile(scratchMap, sourceMap, pos)) {
        eraserBrush->applyErase(*tile, intent.context, superUndraw);
      }
    }
  }

  void resolve(Domain::ChunkedMap &scratchMap, const PlacementIntent &intent,
               const std::vector<Domain::Position> &affected) const override {
    VectorClearGuard clearGuard{nonPrunablePositions_};
    const auto *registry = intent.context.brushRegistry;
    if (!registry) {
      return;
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
        for (const auto &item : tile->getItems()) {
          if (!item) {
            continue;
          }
          const auto sid = static_cast<uint16_t>(item->getServerId());
          auto consider = [&](const Brushes::IBrush *b) {
            if (!b) {
              return;
            }
            if (b->getType() == Brushes::BrushType::Wall) {
              if (const auto *wb =
                      dynamic_cast<const Brushes::WallBrush *>(b);
                  wb && std::find(walls.begin(), walls.end(), wb) ==
                            walls.end()) {
                walls.push_back(wb);
              }
            } else if (const auto *tb =
                           dynamic_cast<const Brushes::TableBrush *>(b);
                       tb && std::find(tables.begin(), tables.end(), tb) ==
                                 tables.end()) {
              tables.push_back(tb);
            } else if (const auto *cb =
                           dynamic_cast<const Brushes::CarpetBrush *>(b);
                       cb && std::find(carpets.begin(), carpets.end(), cb) ==
                                 carpets.end()) {
              carpets.push_back(cb);
            }
          };
          if (item->getOwnerBrushId() != Brushes::InvalidBrushId) {
            consider(registry->getBrushById(item->getOwnerBrushId()));
          }
          for (auto *b : registry->getBrushesForItem(sid)) {
            consider(b);
          }
        }
      }

      for (const auto *wb : walls) {
        wb->rebuildTile(scratchMap, pos, intent.context.rng);
      }
      for (const auto *tb : tables) {
        tb->rebuildTile(scratchMap, pos, intent.context.rng);
      }
      for (const auto *cb : carpets) {
        cb->rebuildTile(scratchMap, pos, intent.context.rng);
      }

      const Brushes::GroundBrush *gb =
          (tile && tile->hasGround())
              ? Brushes::GroundBrush::resolveGroundBrush(*registry, *tile)
              : findNeighborGroundBrush(scratchMap, *registry, pos, false);
      const bool protectedPos = containsPosition(nonPrunablePositions_, pos);
      const bool existedBeforeRebuild = (scratchMap.getTile(pos) != nullptr);
      if (gb) {
        gb->rebuildTile(scratchMap, pos, intent.context);
        if (existedBeforeRebuild && protectedPos &&
            scratchMap.getTile(pos) == nullptr) {
          scratchMap.getOrCreateTile(pos);
        }
      }

      if (auto *after = scratchMap.getTile(pos);
          after && !protectedPos &&
          Domain::canPruneEmptyTile(scratchMap, *after)) {
        scratchMap.removeTile(pos);
      }
    }
  }

private:
  mutable std::vector<Domain::Position> nonPrunablePositions_;
};

} // namespace

std::vector<Domain::Position>
expandByOne(std::span<const Domain::Position> centers) {
  std::vector<Domain::Position> positions;
  positions.reserve(centers.size() * 9);
  for (const auto &center : centers) {
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        positions.emplace_back(center.x + dx, center.y + dy, center.z);
      }
    }
  }
  return Utils::dedupeAndSortPositions(std::move(positions));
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
