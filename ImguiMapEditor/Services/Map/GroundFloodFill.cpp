#include "GroundFloodFill.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Services/Map/GroundFloodFillTarget.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>
#include <spdlog/spdlog.h>

namespace MapEditor::Services::Map {

namespace {

constexpr int32_t kInitialTierRadius = 64;

constexpr std::array<std::pair<int32_t, int32_t>, 4> kDiagonalDirs{{
    {-1, -1},
    {1, -1},
    {-1, 1},
    {1, 1},
}};

struct TieredVisitedGrid {
  int32_t originX = 0;
  int32_t originY = 0;
  int32_t maxRadius = 64;
  int32_t tierRadius = 64;
  int32_t stride = 129;
  std::vector<uint8_t> cells;

  TieredVisitedGrid(int32_t ox, int32_t oy, int32_t maxR)
      : originX(ox), originY(oy), maxRadius(maxR),
        tierRadius(std::min(maxR, kInitialTierRadius)),
        stride(2 * tierRadius + 1),
        cells(static_cast<size_t>(stride) * static_cast<size_t>(stride), 0) {}

  [[nodiscard]] bool withinCurrentTier(int32_t x, int32_t y) const noexcept {
    const int64_t dx = static_cast<int64_t>(x) - originX;
    const int64_t dy = static_cast<int64_t>(y) - originY;
    return std::abs(dx) <= tierRadius && std::abs(dy) <= tierRadius;
  }

  [[nodiscard]] bool isVisited(int32_t x, int32_t y) const noexcept {
    if (!withinCurrentTier(x, y)) {
      return false;
    }
    const size_t idx =
        static_cast<size_t>(x - originX + tierRadius) +
        static_cast<size_t>(y - originY + tierRadius) *
            static_cast<size_t>(stride);
    return cells[idx] != 0;
  }

  void promoteToMax() {
    if (tierRadius >= maxRadius) {
      return;
    }
    const int32_t oldRadius = tierRadius;
    const int32_t oldStride = stride;
    const int32_t newRadius = maxRadius;
    const int32_t newStride = 2 * newRadius + 1;
    const int32_t offset = newRadius - oldRadius;

    std::vector<uint8_t> expanded(
        static_cast<size_t>(newStride) * static_cast<size_t>(newStride), 0);
    for (int32_t row = 0; row < oldStride; ++row) {
      const size_t srcOff = static_cast<size_t>(row) * static_cast<size_t>(oldStride);
      const size_t dstOff =
          static_cast<size_t>(row + offset) * static_cast<size_t>(newStride) +
          static_cast<size_t>(offset);
      std::copy_n(cells.data() + srcOff, static_cast<size_t>(oldStride),
                  expanded.data() + dstOff);
    }
    cells = std::move(expanded);
    tierRadius = newRadius;
    stride = newStride;
  }

  bool markVisited(int32_t x, int32_t y) {
    if (!withinCurrentTier(x, y)) {
      promoteToMax();
    }
    const size_t idx =
        static_cast<size_t>(x - originX + tierRadius) +
        static_cast<size_t>(y - originY + tierRadius) *
            static_cast<size_t>(stride);
    if (cells[idx] != 0) {
      return false;
    }
    cells[idx] = 1;
    return true;
  }
};

} // namespace

std::vector<Domain::Position> collectGroundFloodFillForSeed(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const GroundFillSeed &seed, const Domain::Position &radiusOrigin,
    size_t max_tiles, bool *outCapped, const GroundFloodFillOptions *options) {
  if (outCapped) {
    *outCapped = false;
  }
  if (seed.kind != GroundFillSeed::Kind::GroundPatch || max_tiles == 0 ||
      !Fill::withinMapBounds(map, seed.seedPos.x, seed.seedPos.y,
                             seed.seedPos.z)) {
    return {};
  }

  const int32_t maxRadius = options
                                ? std::clamp<int32_t>(
                                      options->max_radius, 1,
                                      Fill::kDefaultMaxFloodRadius)
                                : Fill::kDefaultMaxFloodRadius;
  if (std::abs(static_cast<int64_t>(seed.seedPos.x) -
               static_cast<int64_t>(radiusOrigin.x)) > maxRadius ||
      std::abs(static_cast<int64_t>(seed.seedPos.y) -
               static_cast<int64_t>(radiusOrigin.y)) > maxRadius) {
    if (outCapped) {
      *outCapped = true;
    }
    return {};
  }
  const bool constrainToRoom = options ? options->constrain_to_room : false;
  const bool includeWallBoundary =
      options ? options->include_wall_boundary_ground : true;
  const ClientDataService *clientData =
      options ? options->client_data : nullptr;

  const size_t effectiveMaxTiles =
      (seed.matchEmpty && options) ? std::min(max_tiles, options->max_empty_tiles)
                                   : max_tiles;
  if (effectiveMaxTiles == 0) {
    return {};
  }

  const GroundPatchMatcher matcher(registry, clientData, seed.sourceBrush,
                                   seed.rawGroundId, seed.matchEmpty);

  std::vector<Domain::Position> result;
  result.reserve(std::min<size_t>(effectiveMaxTiles, 1024));
  TieredVisitedGrid visited(radiusOrigin.x, radiusOrigin.y, maxRadius);
  std::queue<Domain::Position> queue;

  visited.markVisited(seed.seedPos.x, seed.seedPos.y);
  queue.push(seed.seedPos);

  auto tryEnqueue = [&](int64_t nx64, int64_t ny64, int16_t z,
                        bool &hitTileCap) {
    if (nx64 < std::numeric_limits<int32_t>::min() ||
        nx64 > std::numeric_limits<int32_t>::max() ||
        ny64 < std::numeric_limits<int32_t>::min() ||
        ny64 > std::numeric_limits<int32_t>::max()) {
      return;
    }
    const int32_t nx = static_cast<int32_t>(nx64);
    const int32_t ny = static_cast<int32_t>(ny64);
    if (!Fill::withinMapBounds(map, nx, ny, z)) {
      return;
    }
    const bool outOfRadius =
        std::abs(nx64 - static_cast<int64_t>(radiusOrigin.x)) > maxRadius ||
        std::abs(ny64 - static_cast<int64_t>(radiusOrigin.y)) > maxRadius;
    if (!outOfRadius && visited.isVisited(nx, ny)) {
      return;
    }
    const Domain::Position next{nx, ny, z};
    const Domain::Tile *nt = map.getTile(next);
    if (!matcher.matchesGround(nt)) {
      return;
    }
    if (constrainToRoom && nt &&
        Fill::isWallOrDoorTile(*nt, &registry, clientData)) {
      return;
    }
    if (outOfRadius) {
      if (outCapped) {
        *outCapped = true;
      }
      return;
    }
    if (result.size() + queue.size() >= effectiveMaxTiles) {
      hitTileCap = true;
      if (outCapped) {
        *outCapped = true;
      }
      return;
    }
    if (visited.markVisited(nx, ny)) {
      queue.push(next);
    }
  };

  // Phase 1: 4-cardinal interior BFS (+ safe diagonal border-corner bridge for
  // thin curved shorelines without leaking across room wall corners).
  bool hitTileCap = false;
  while (!queue.empty()) {
    const Domain::Position pos = queue.front();
    queue.pop();
    result.push_back(pos);

    for (const auto &[dx, dy] : Fill::kFillCardinalDirs) {
      tryEnqueue(static_cast<int64_t>(pos.x) + dx,
                 static_cast<int64_t>(pos.y) + dy, seed.seedPos.z, hitTileCap);
    }

    if (seed.sourceBrush != nullptr && !seed.matchEmpty) {
      for (const auto &[dx, dy] : kDiagonalDirs) {
        const int64_t nx64 = static_cast<int64_t>(pos.x) + dx;
        const int64_t ny64 = static_cast<int64_t>(pos.y) + dy;
        if (nx64 < std::numeric_limits<int32_t>::min() ||
            nx64 > std::numeric_limits<int32_t>::max() ||
            ny64 < std::numeric_limits<int32_t>::min() ||
            ny64 > std::numeric_limits<int32_t>::max()) {
          continue;
        }
        const int32_t nx = static_cast<int32_t>(nx64);
        const int32_t ny = static_cast<int32_t>(ny64);
        const bool diagInRadius =
            std::abs(nx64 - static_cast<int64_t>(radiusOrigin.x)) <= maxRadius &&
            std::abs(ny64 - static_cast<int64_t>(radiusOrigin.y)) <= maxRadius;
        if ((diagInRadius && visited.isVisited(nx, ny)) ||
            visited.isVisited(nx, pos.y) ||
            visited.isVisited(pos.x, ny)) {
          continue;
        }
        const Domain::Tile *o1 = map.getTile(nx, pos.y, seed.seedPos.z);
        const Domain::Tile *o2 = map.getTile(pos.x, ny, seed.seedPos.z);
        if (constrainToRoom &&
            ((o1 && Fill::isWallOrDoorTile(*o1, &registry, clientData)) ||
             (o2 && Fill::isWallOrDoorTile(*o2, &registry, clientData)))) {
          continue;
        }
        const bool bridgedByBorder =
            (o1 && matcher.tileHasTargetBorder(*o1)) ||
            (o2 && matcher.tileHasTargetBorder(*o2));
        if (bridgedByBorder) {
          tryEnqueue(nx64, ny64, seed.seedPos.z, hitTileCap);
        }
      }
    }
  }

  // Phase 2: Magic Wand allow_wall_boundary parity - include matching ground
  // directly under 8-adjacent enclosing walls/doors without expanding past them.
  if (constrainToRoom && includeWallBoundary && !seed.matchEmpty &&
      !hitTileCap) {
    const size_t interiorCount = result.size();
    for (size_t i = 0; i < interiorCount; ++i) {
      const Domain::Position &pos = result[i];
      for (int32_t dy = -1; dy <= 1; ++dy) {
        const int64_t ny64 = static_cast<int64_t>(pos.y) + dy;
        if (ny64 < std::numeric_limits<int32_t>::min() ||
            ny64 > std::numeric_limits<int32_t>::max()) {
          continue;
        }
        for (int32_t dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0) {
            continue;
          }
          const int64_t nx64 = static_cast<int64_t>(pos.x) + dx;
          if (nx64 < std::numeric_limits<int32_t>::min() ||
              nx64 > std::numeric_limits<int32_t>::max()) {
            continue;
          }
          const int32_t nx = static_cast<int32_t>(nx64);
          const int32_t ny = static_cast<int32_t>(ny64);
          if (!Fill::withinMapBounds(map, nx, ny, seed.seedPos.z)) {
            continue;
          }
          const bool outOfRadius =
              std::abs(nx64 - static_cast<int64_t>(radiusOrigin.x)) > maxRadius ||
              std::abs(ny64 - static_cast<int64_t>(radiusOrigin.y)) > maxRadius;
          if (!outOfRadius && visited.isVisited(nx, ny)) {
            continue;
          }
          const Domain::Position next{nx, ny, seed.seedPos.z};
          const Domain::Tile *nt = map.getTile(next);
          if (!nt || !nt->hasGround() ||
              !Fill::isWallOrDoorTile(*nt, &registry, clientData) ||
              !matcher.matchesGround(nt)) {
            continue;
          }
          if (outOfRadius) {
            if (outCapped) {
              *outCapped = true;
            }
            continue;
          }
          if (result.size() >= effectiveMaxTiles) {
            if (outCapped) {
              *outCapped = true;
            }
            return result;
          }
          if (visited.markVisited(nx, ny)) {
            result.push_back(next);
          }
        }
      }
    }
  }

  return result;
}

std::vector<Domain::Position> collectGroundFloodFill(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const Domain::Position &start_pos, const Brushes::GroundBrush &brush,
    size_t max_tiles, bool *outCapped, const GroundFloodFillOptions *options) {
  if (outCapped) {
    *outCapped = false;
  }
  if (max_tiles == 0 ||
      !Fill::withinMapBounds(map, start_pos.x, start_pos.y, start_pos.z)) {
    return {};
  }
  const ClientDataService *clientData =
      options ? options->client_data : nullptr;
  const GroundFillSeed seed =
      resolveGroundFillSeed(map, registry, clientData, start_pos, brush, options);
  return collectGroundFloodFillForSeed(map, registry, seed, start_pos,
                                       max_tiles, outCapped, options);
}

GroundFloodFillPlan planGroundFloodFill(
    const Domain::ChunkedMap &map, const Autoborder::AutoborderEngine &engine,
    const Brushes::GroundBrush &brush, const Domain::Position &start_pos,
    const Brushes::DrawContext &ctx, size_t max_tiles,
    const Autoborder::AutoborderExperimentalConfig *experimentalConfig,
    std::optional<bool> autoBorderOverride,
    const GroundFloodFillOptions *options) {
  if (!ctx.brushRegistry) {
    return {};
  }
  if (max_tiles == 0 ||
      !Fill::withinMapBounds(map, start_pos.x, start_pos.y, start_pos.z)) {
    return {};
  }
  const ClientDataService *clientData =
      options ? options->client_data : ctx.clientData;
  const GroundFillSeed seed = resolveGroundFillSeed(
      map, *ctx.brushRegistry, clientData, start_pos, brush, options);
  if (seed.kind == GroundFillSeed::Kind::None) {
    return {};
  }
  if (seed.kind == GroundFillSeed::Kind::BorderOnly) {
    GroundFloodFillOptions effectiveOpts =
        options ? *options : GroundFloodFillOptions{};
    effectiveOpts.client_data = clientData;
    return planBorderOnlyFill(map, *ctx.brushRegistry, clientData, seed, brush,
                              ctx, &effectiveOpts, max_tiles);
  }
  bool capped = false;
  auto positions = collectGroundFloodFillForSeed(
      map, *ctx.brushRegistry, seed, start_pos, max_tiles, &capped, options);
  if (positions.empty()) {
    return {};
  }
  if (capped) {
    spdlog::warn(
        "[GroundFloodFill] Fill reached safety limit ({} tiles) at ({}, {}, {})",
        positions.size(), start_pos.x, start_pos.y, start_pos.z);
  }
  return planGroundFillForPositions(map, engine, brush, positions, ctx,
                                    experimentalConfig, capped,
                                    autoBorderOverride);
}

GroundFloodFillResult applyGroundFloodFill(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const Autoborder::AutoborderEngine &engine,
    const Brushes::GroundBrush &brush, const Domain::Position &start_pos,
    const Brushes::DrawContext &ctx, size_t max_tiles,
    const Autoborder::AutoborderExperimentalConfig *experimentalConfig,
    const GroundFloodFillOptions *options) {
  GroundFloodFillResult out;
  auto plan = planGroundFloodFill(map, engine, brush, start_pos, ctx, max_tiles,
                                  experimentalConfig, std::nullopt, options);
  out.capped = plan.capped;
  if (!plan.valid || plan.diffs.empty()) {
    return out;
  }

  out.changed_positions.reserve(plan.diffs.size());
  for (const auto &diff : plan.diffs) {
    out.changed_positions.push_back(diff.position);
  }

  history.beginOperation("Flood fill: " + brush.getName(),
                         Domain::History::ActionType::Draw, nullptr);
  Autoborder::applyTileDiffsWithHistory(map, history, std::move(plan.diffs));
  history.endOperation(&map, nullptr);

  out.applied = true;
  out.filled_tiles = plan.affected_positions.size();
  return out;
}

} // namespace MapEditor::Services::Map
