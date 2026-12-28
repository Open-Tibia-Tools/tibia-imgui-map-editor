#include "Services/Map/MapBorderizeService.h"

#include "Brushes/Behaviors/WeightedSelection.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <memory>
#include <random>
#include <vector>

namespace MapEditor::Services {

namespace {

bool isWithinMapBounds(const Domain::ChunkedMap &map, int64_t x, int64_t y,
                       int64_t z) noexcept {
  if (x < 0 || y < 0 || z < Domain::ChunkedMap::FLOOR_MIN ||
      z > Domain::ChunkedMap::FLOOR_MAX) {
    return false;
  }
  if (map.getWidth() > 0 && x >= static_cast<int64_t>(map.getWidth())) {
    return false;
  }
  if (map.getHeight() > 0 && y >= static_cast<int64_t>(map.getHeight())) {
    return false;
  }
  return true;
}

bool sameTileState(const Domain::Tile *lhs, const Domain::Tile *rhs) {
  if (lhs == rhs) {
    return true;
  }
  if (!lhs || !rhs) {
    return false;
  }
  return lhs->hasSameState(rhs);
}

bool hasOuterZilchRule(const Brushes::GroundBrush &brush) {
  if (brush.hasOptionalBorderRule()) {
    return true;
  }
  return std::ranges::any_of(brush.getBorderRules(), [](const auto &rule) {
    return rule.outer && rule.targetNone;
  });
}

const Brushes::GroundBrush *
findNeighborGroundBrush(const Domain::ChunkedMap &map,
                        const Brushes::BrushRegistry &registry,
                        const Domain::Position &pos) {
  for (int32_t dy = -1; dy <= 1; ++dy) {
    for (int32_t dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0) {
        continue;
      }
      if (const Domain::Tile *neighbor =
              map.getTile(pos.x + dx, pos.y + dy, pos.z)) {
        if (const auto *gb =
                Brushes::GroundBrush::resolveGroundBrush(registry, *neighbor)) {
          return gb;
        }
      }
    }
  }
  return nullptr;
}

} // namespace

size_t MapBorderizeService::borderizeMap(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const Brushes::BrushRegistry &registry,
    const ClientDataService *client_data,
    const BrushSettingsService *brush_settings,
    std::vector<Domain::Position> *out_mutated_tiles) {
  const Autoborder::AutoborderExperimentalConfig *exp_cfg =
      brush_settings ? &brush_settings->getExperimentalAutoborder() : nullptr;

  std::vector<Domain::Position> candidates;
  candidates.reserve(map.getTileCount());

  map.forEachTile([&](const Domain::Tile *tile) {
    if (!tile) {
      return;
    }
    const Domain::Position pos = tile->getPosition();
    candidates.push_back(pos);

    if (const auto *gb =
            Brushes::GroundBrush::resolveGroundBrush(registry, *tile);
        gb && hasOuterZilchRule(*gb)) {
      for (int32_t dy = -1; dy <= 1; ++dy) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0) {
            continue;
          }
          const int64_t nx = static_cast<int64_t>(pos.x) + dx;
          const int64_t ny = static_cast<int64_t>(pos.y) + dy;
          if (!isWithinMapBounds(map, nx, ny, pos.z)) {
            continue;
          }
          const Domain::Position npos(static_cast<int32_t>(nx),
                                      static_cast<int32_t>(ny), pos.z);
          if (!map.getTile(npos)) {
            candidates.push_back(npos);
          }
        }
      }
    }
  });

  if (candidates.empty()) {
    return 0;
  }

  candidates = Utils::dedupeAndSortPositions(std::move(candidates));

  Brushes::DrawContext border_ctx;
  border_ctx.brushSettings = brush_settings;
  border_ctx.clientData =
      client_data ? client_data : registry.getClientDataService();
  border_ctx.brushRegistry = &registry;
  border_ctx.experimentalConfig = exp_cfg;

  history.beginOperation("Borderize map", Domain::History::ActionType::Other);

  size_t mutated_count = 0;
  for (const auto &pos : candidates) {
    const Domain::Tile *before_tile = map.getTile(pos);

    const Brushes::GroundBrush *ground_brush =
        before_tile
            ? Brushes::GroundBrush::resolveGroundBrush(registry, *before_tile)
            : nullptr;
    if (!ground_brush &&
        (!before_tile ||
         !Brushes::GroundBrush::hasEffectiveGround(registry, *before_tile))) {
      ground_brush = findNeighborGroundBrush(map, registry, pos);
    }
    if (!ground_brush) {
      continue;
    }

    std::unique_ptr<Domain::Tile> before_clone =
        before_tile ? before_tile->clone() : nullptr;

    ground_brush->rebuildTile(
        map, pos, nullptr, brush_settings ? &border_ctx : nullptr);

    const Domain::Tile *after_tile = map.getTile(pos);
    if (!sameTileState(before_clone.get(), after_tile)) {
      history.recordTileBefore(pos, before_clone.get());
      ++mutated_count;
      if (out_mutated_tiles) {
        out_mutated_tiles->push_back(pos);
      }
    }
  }

  if (mutated_count == 0) {
    history.cancelOperation();
    return 0;
  }

  map.markChanged();
  history.endOperation(&map);
  return mutated_count;
}

size_t MapBorderizeService::randomizeMap(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const Brushes::BrushRegistry &registry,
    const ClientDataService *client_data,
    std::vector<Domain::Position> *out_mutated_tiles) {
  const ClientDataService *resolved_client_data =
      client_data ? client_data : registry.getClientDataService();

  struct RandomizeTarget {
    Domain::Position pos;
    const Brushes::GroundBrush *brush = nullptr;
  };
  std::vector<RandomizeTarget> targets;
  targets.reserve(map.getTileCount());

  map.forEachTile([&](const Domain::Tile *tile) {
    if (!tile || !tile->hasGround()) {
      return;
    }
    if (Brushes::GroundBrush::resolveBorderBaseGroundId(registry, tile->getGround()) != 0) {
      return;
    }
    const auto *gb = Brushes::GroundBrush::resolveGroundBrush(registry, *tile);
    if (!gb || !gb->isReRandomizable()) {
      return;
    }
    size_t drawable_count = 0;
    for (const auto &[id, chance] : gb->getGroundItems()) {
      if (id != 0 && chance > 0) {
        ++drawable_count;
      }
    }
    if (drawable_count > 1) {
      targets.push_back({tile->getPosition(), gb});
    }
  });

  if (targets.empty()) {
    return 0;
  }

  std::mt19937 rng(std::random_device{}());
  std::vector<uint32_t> weights;
  std::vector<uint16_t> ids;

  history.beginOperation("Randomize map", Domain::History::ActionType::Other);

  size_t mutated_count = 0;
  for (const auto &target : targets) {
    Domain::Tile *tile = map.getTile(target.pos);
    Domain::Item *ground = tile ? tile->getGround() : nullptr;
    if (!tile || !ground) {
      continue;
    }

    weights.clear();
    ids.clear();
    for (const auto &[id, chance] : target.brush->getGroundItems()) {
      if (id != 0 && chance > 0) {
        ids.push_back(id);
        weights.push_back(chance);
      }
    }
    if (ids.empty()) {
      continue;
    }

    const auto picked = Brushes::WeightedSelection::select(rng, weights);
    uint16_t new_id = picked ? ids[*picked] : ids.front();
    if (const auto *md = registry.getBorderItemMetadata(new_id);
        md && md->groundEquivalent != 0) {
      new_id = md->groundEquivalent;
    }

    if (new_id == 0 || new_id == ground->getServerId()) {
      continue;
    }

    const Domain::ItemType *type =
        resolved_client_data ? resolved_client_data->getItemTypeByServerId(new_id)
                             : nullptr;
    if (resolved_client_data && !type) {
      continue;
    }
    if (!resolved_client_data &&
        (ground->getType() != nullptr || ground->getClientId() != 0)) {
      continue;
    }

    history.recordTileBefore(target.pos, tile);
    ground->setServerId(new_id);
    if (type) {
      ground->setType(type);
      ground->setClientId(type->client_id);
    }
    tile->markDirty();

    ++mutated_count;
    if (out_mutated_tiles) {
      out_mutated_tiles->push_back(target.pos);
    }
  }

  if (mutated_count == 0) {
    history.cancelOperation();
    return 0;
  }

  map.markChanged();
  history.endOperation(&map);
  return mutated_count;
}

} // namespace MapEditor::Services
