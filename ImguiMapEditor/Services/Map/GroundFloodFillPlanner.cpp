#include "GroundFloodFill.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <random>

namespace MapEditor::Services::Map {

namespace {

constexpr size_t kMaxFlatMaskCells = 2097152u;

struct FlatPositionMask {
  bool active = false;
  int16_t z = 0;
  int32_t minX = 0;
  int32_t minY = 0;
  int32_t maxX = 0;
  int32_t maxY = 0;
  int32_t width = 0;
  std::vector<uint8_t> cells;

  static FlatPositionMask build(std::span<const Domain::Position> sortedPos) {
    FlatPositionMask mask;
    if (sortedPos.empty()) {
      return mask;
    }
    const int16_t floorZ = sortedPos.front().z;
    int32_t loX = sortedPos.front().x;
    int32_t hiX = loX;
    int32_t loY = sortedPos.front().y;
    int32_t hiY = loY;
    for (const auto &p : sortedPos) {
      if (p.z != floorZ) {
        return mask;
      }
      loX = std::min(loX, p.x);
      hiX = std::max(hiX, p.x);
      loY = std::min(loY, p.y);
      hiY = std::max(hiY, p.y);
    }
    const int64_t w64 = static_cast<int64_t>(hiX) - loX + 1;
    const int64_t h64 = static_cast<int64_t>(hiY) - loY + 1;
    if (w64 <= 0 || h64 <= 0 ||
        static_cast<uint64_t>(w64) * static_cast<uint64_t>(h64) >
            kMaxFlatMaskCells) {
      return mask;
    }
    mask.active = true;
    mask.z = floorZ;
    mask.minX = loX;
    mask.minY = loY;
    mask.maxX = hiX;
    mask.maxY = hiY;
    mask.width = static_cast<int32_t>(w64);
    mask.cells.assign(static_cast<size_t>(w64 * h64), 0u);
    for (const auto &p : sortedPos) {
      mask.cells[static_cast<size_t>(p.x - loX) +
                 static_cast<size_t>(p.y - loY) *
                     static_cast<size_t>(mask.width)] = 1u;
    }
    return mask;
  }

  [[nodiscard]] bool contains(const Domain::Position &p,
                              std::span<const Domain::Position> fallbackSorted) const {
    if (!active) {
      return std::binary_search(fallbackSorted.begin(), fallbackSorted.end(), p);
    }
    if (p.z != z || p.x < minX || p.x > maxX || p.y < minY || p.y > maxY) {
      return false;
    }
    return cells[static_cast<size_t>(p.x - minX) +
                 static_cast<size_t>(p.y - minY) *
                     static_cast<size_t>(width)] != 0u;
  }
};

} // namespace

GroundFloodFillPlan planGroundFillForPositions(
    const Domain::ChunkedMap &map, const Autoborder::AutoborderEngine &engine,
    const Brushes::GroundBrush &brush,
    std::span<const Domain::Position> positions,
    const Brushes::DrawContext &ctx,
    const Autoborder::AutoborderExperimentalConfig *experimentalConfig,
    bool capped, std::optional<bool> autoBorderOverride) {
  GroundFloodFillPlan out;
  out.capped = capped;
  if (!ctx.brushRegistry || positions.empty()) {
    return out;
  }

  std::vector<Domain::Position> validPositions;
  validPositions.reserve(positions.size());
  for (const auto &pos : positions) {
    if (Fill::withinMapBounds(map, pos.x, pos.y, pos.z)) {
      validPositions.push_back(pos);
    }
  }
  if (validPositions.empty()) {
    return out;
  }

  std::sort(validPositions.begin(), validPositions.end());
  validPositions.erase(
      std::unique(validPositions.begin(), validPositions.end()),
      validPositions.end());

  Autoborder::AutoborderExperimentalConfig floodExpCfg;
  if (const Autoborder::AutoborderExperimentalConfig *effectiveExperimental =
          experimentalConfig ? experimentalConfig : ctx.experimentalConfig) {
    floodExpCfg.z_order_mode = effectiveExperimental->z_order_mode;
  }

  const uint32_t seed = ctx.rng ? (*ctx.rng)() : Utils::kFnvOffsetBasis;

  Autoborder::PlacementIntent intent;
  intent.brush = &brush;
  intent.mode = Autoborder::PlacementMode::Draw;
  intent.context = ctx;
  intent.context.modifiers &= ~Brushes::Modifiers::Alt;
  intent.context.altReplace = nullptr;
  intent.context.ownerBrushId = ctx.brushRegistry->getBrushId(&brush);
  intent.context.experimentalConfig = &floodExpCfg;
  intent.context.activeStrokeBrush = &brush;
  intent.experimentalConfig = &floodExpCfg;
  intent.seed = seed;
  intent.skipFeathering = true;
  intent.positions = validPositions;

  const bool autoBorder =
      autoBorderOverride.has_value()
          ? *autoBorderOverride
          : (!ctx.brushSettings || ctx.brushSettings->getAutoBorder());
  const uint16_t previewGroundId = brush.getPreviewItemId();
  const bool useFastInterior =
      autoBorder && previewGroundId != 0 && engine.canPlan(intent) &&
      validPositions.size() > 64 &&
      (!ctx.brushSettings ||
       (!ctx.brushSettings->getProtectWalls() &&
        !ctx.brushSettings->getProtectMountains() &&
        !ctx.brushSettings->getAlwaysApplyOptionalBorder()));

  if (useFastInterior) {
    const FlatPositionMask validMask = FlatPositionMask::build(validPositions);
    std::vector<Domain::Position> interior;
    std::vector<Domain::Position> perimeter;
    interior.reserve(validPositions.size());
    perimeter.reserve(validPositions.size() / 2);
    for (const auto &p : validPositions) {
      const Domain::Tile *before = map.getTile(p);
      bool isInterior = !(before && before->hasOptionalBorder());
      for (int32_t dy = -1; dy <= 1 && isInterior; ++dy) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0) {
            continue;
          }
          const int64_t nx64 = static_cast<int64_t>(p.x) + dx;
          const int64_t ny64 = static_cast<int64_t>(p.y) + dy;
          if (nx64 < std::numeric_limits<int32_t>::min() ||
              nx64 > std::numeric_limits<int32_t>::max() ||
              ny64 < std::numeric_limits<int32_t>::min() ||
              ny64 > std::numeric_limits<int32_t>::max()) {
            isInterior = false;
            break;
          }
          const Domain::Position np{static_cast<int32_t>(nx64),
                                    static_cast<int32_t>(ny64), p.z};
          if (!validMask.contains(np, validPositions)) {
            isInterior = false;
            break;
          }
        }
      }
      if (isInterior) {
        interior.push_back(p);
      } else {
        perimeter.push_back(p);
      }
    }

    // Reuse one deterministic MT19937 seeded from (seed, brush, variation,
    // modifiers, count) across sorted loops to avoid per-tile 2.5 KB init.
    uint32_t baseSeed = seed;
    Utils::mixSeed(baseSeed, brush.getName());
    Utils::mixSeed(baseSeed, static_cast<uint32_t>(ctx.variation));
    Utils::mixSeed(baseSeed, intent.context.modifiers);
    Utils::mixSeed(baseSeed, static_cast<uint32_t>(validPositions.size()));
    std::mt19937 rng(baseSeed);
    Brushes::DrawContext sharedCtx = intent.context;
    sharedCtx.rng = &rng;

    out.diffs.reserve(validPositions.size());
    for (const auto &p : interior) {
      const Domain::Tile *before = map.getTile(p);
      std::unique_ptr<Domain::Tile> after =
          before ? before->clone() : std::make_unique<Domain::Tile>(p);
      after->removeItemsIf([reg = ctx.brushRegistry](const Domain::Item *item) {
        return item && reg->isRegisteredBorderItem(
                           static_cast<uint16_t>(item->getServerId()));
      });
      const bool placed = brush.placeGroundTile(*after, sharedCtx);
      if (before ? !before->hasSameState(after.get()) : placed) {
        out.diffs.push_back({.position = p, .after = std::move(after)});
      }
    }

    if (!perimeter.empty()) {
      const FlatPositionMask interiorMask = FlatPositionMask::build(interior);
      auto expandWithinBounds = [&](std::span<const Domain::Position> src,
                                    bool excludeInterior) {
        std::vector<Domain::Position> expanded;
        expanded.reserve(src.size() * 9);
        for (const auto &p : src) {
          for (int32_t dy = -1; dy <= 1; ++dy) {
            const int64_t ny64 = static_cast<int64_t>(p.y) + dy;
            if (ny64 < std::numeric_limits<int32_t>::min() ||
                ny64 > std::numeric_limits<int32_t>::max()) {
              continue;
            }
            for (int32_t dx = -1; dx <= 1; ++dx) {
              const int64_t nx64 = static_cast<int64_t>(p.x) + dx;
              if (nx64 < std::numeric_limits<int32_t>::min() ||
                  nx64 > std::numeric_limits<int32_t>::max()) {
                continue;
              }
              const Domain::Position np{static_cast<int32_t>(nx64),
                                        static_cast<int32_t>(ny64), p.z};
              if (Fill::withinMapBounds(map, np.x, np.y, np.z) &&
                  (!excludeInterior ||
                   !interiorMask.contains(np, interior))) {
                expanded.push_back(np);
              }
            }
          }
        }
        std::sort(expanded.begin(), expanded.end());
        expanded.erase(std::unique(expanded.begin(), expanded.end()),
                       expanded.end());
        return expanded;
      };

      const auto affectedPerimeter = expandWithinBounds(perimeter, true);
      const auto readPositions = expandWithinBounds(affectedPerimeter, false);
      Domain::ChunkedMap scratchMap;
      for (const auto &rp : readPositions) {
        if (interiorMask.contains(rp, interior)) {
          auto *stub = scratchMap.getOrCreateTile(rp);
          stub->emplaceGround(previewGroundId, nullptr);
          stub->setGroundBrushId(intent.context.ownerBrushId);
        } else if (const auto *existing = map.getTile(rp)) {
          scratchMap.setTile(rp, existing->clone());
        }
      }
      for (const auto &p : perimeter) {
        const bool existedBefore = (scratchMap.getTile(p) != nullptr);
        if (auto *tile = scratchMap.getOrCreateTile(p)) {
          if (!brush.placeGroundTile(*tile, sharedCtx) && !existedBefore) {
            scratchMap.removeTile(p);
          }
        }
      }
      for (const auto &pos : affectedPerimeter) {
        brush.rebuildTile(scratchMap, pos, sharedCtx);
      }
      for (const auto &pos : affectedPerimeter) {
        const Domain::Tile *before = map.getTile(pos);
        const Domain::Tile *after = scratchMap.getTile(pos);
        if (before != nullptr && after == nullptr &&
            Domain::hasMapMetadataAt(map, pos)) {
          after = scratchMap.getOrCreateTile(pos);
        }
        const bool same = (before == after) ||
                          (before && after && before->hasSameState(after));
        if (!same) {
          out.diffs.push_back(
              {.position = pos, .after = after ? after->clone() : nullptr});
        }
      }
    }
  } else if (autoBorder && engine.canPlan(intent)) {
    Services::Autoborder::AutoborderScratch scratch;
    engine.planInto(map, intent, scratch, out.diffs, false);
  } else {
    out.diffs.reserve(validPositions.size());
    for (const auto &pos : validPositions) {
      const Domain::Tile *before = map.getTile(pos);
      std::unique_ptr<Domain::Tile> after =
          before ? before->clone() : std::make_unique<Domain::Tile>(pos);
      if (brush.placeGroundTile(*after, intent.context)) {
        const bool differs = !before || !before->hasSameState(after.get());
        if (differs) {
          out.diffs.push_back({.position = pos, .after = std::move(after)});
        }
      }
    }
  }

  // Prune unchanged or barrier-filtered tiles from affected_positions so
  // callers never highlight or report untouched tiles.
  if (!out.diffs.empty()) {
    std::vector<Domain::Position> diffPositions;
    diffPositions.reserve(out.diffs.size());
    for (const auto &d : out.diffs) {
      diffPositions.push_back(d.position);
    }
    std::sort(diffPositions.begin(), diffPositions.end());
    validPositions.erase(
        std::remove_if(validPositions.begin(), validPositions.end(),
                       [&diffPositions](const Domain::Position &p) {
                         return !std::binary_search(diffPositions.begin(),
                                                    diffPositions.end(), p);
                       }),
        validPositions.end());
    out.affected_positions = std::move(validPositions);
  } else {
    out.affected_positions.clear();
  }
  out.valid = !out.diffs.empty();
  return out;
}

} // namespace MapEditor::Services::Map
