#include "PreviewOcclusionCollector.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Tile.h"
#include "IO/Loader/SourceFragments.h"
#include "PreviewInternalHelpers.h"
#include "Services/ClientDataService.h"
#include "Services/TechnicalItemRegistry.h"
#include <algorithm>
#include <cmath>

namespace MapEditor::Services::Preview {

namespace {

[[nodiscard]] inline uint64_t packWorldKey(int32_t x, int32_t y,
                                           int16_t z) noexcept {
  const uint64_t ux = static_cast<uint64_t>(static_cast<uint32_t>(x) & 0xFFFFFFu);
  const uint64_t uy = static_cast<uint64_t>(static_cast<uint32_t>(y) & 0xFFFFFFu);
  const uint64_t uz = static_cast<uint64_t>(static_cast<uint16_t>(z));
  return (uz << 48) | (uy << 24) | ux;
}

[[nodiscard]] inline size_t hashPackedKey(uint64_t k) noexcept {
  k ^= k >> 33;
  k *= 0xff51afd7ed558ccdULL;
  k ^= k >> 33;
  k *= 0xc4ceb9fe1a85ec53ULL;
  k ^= k >> 33;
  return static_cast<size_t>(k);
}

[[nodiscard]] inline size_t nextPow2(size_t value, size_t minCap = 64) noexcept {
  size_t cap = minCap;
  while (cap < value) {
    cap <<= 1;
  }
  return cap;
}

[[nodiscard]] inline bool isStrictlyAfter(int32_t qx, int32_t qy,
                                          int32_t minDiag,
                                          int32_t minX) noexcept {
  const int32_t qDiag = qx + qy;
  return (qDiag > minDiag) || (qDiag == minDiag && qx > minX);
}

template <typename Slot>
void bumpGeneration(std::vector<Slot> &table, uint32_t &gen,
                    size_t &count) noexcept {
  count = 0;
  if (table.empty()) {
    return;
  }
  ++gen;
  if (gen == 0) {
    for (auto &slot : table) {
      slot.gen = 0;
    }
    gen = 1;
  }
}

template <typename Slot>
void growAndRehash(std::vector<Slot> &table, uint32_t gen, size_t targetCap) {
  const size_t newCap = nextPow2(targetCap, 64);
  if (newCap <= table.size()) {
    return;
  }
  std::vector<Slot> next(newCap);
  const size_t mask = newCap - 1;
  for (const auto &old : table) {
    if (old.gen != gen) {
      continue;
    }
    size_t idx = hashPackedKey(old.key) & mask;
    while (next[idx].gen == gen) {
      idx = (idx + 1) & mask;
    }
    next[idx] = old;
  }
  table = std::move(next);
}

[[nodiscard]] bool isDrawableOccluderType(const Domain::ItemDefinition *type,
                                          const ClientDataService *clientData,
                                          const TechnicalItemRegistry *techItems) noexcept {
  if (!type || !type->isValidForRendering() || type->sprite_ids.empty()) {
    return false;
  }
  if (!techItems) {
    return true;
  }
  const bool hasOtb =
      clientData && clientData->getDataSource() != Domain::ItemDataSource::Protobuf;
  return techItems->classify(type->server_id, type->client_id, hasOtb) ==
         Core::TileIndicatorType::None;
}

[[nodiscard]] bool tileHasActiveOccluder(const Domain::Tile &tile,
                                         const Domain::Position &pos,
                                         const ClientDataService *clientData,
                                         const TechnicalItemRegistry *techItems,
                                         const PreviewOcclusionScratch &scratch) {
  constexpr int32_t kMaxElev =
      static_cast<int32_t>(Config::Rendering::MAX_TILE_ELEVATION);
  int32_t elevPx = 0;

  if (const auto *ground = tile.getGround()) {
    if (const auto *type = resolveItemType(ground, clientData);
        isDrawableOccluderType(type, clientData, techItems)) {
      if (itemOverlapsCoveredCells(*type, pos, 0, scratch)) return true;
      if (type->hasElevation()) {
        elevPx = std::min(kMaxElev, elevPx + static_cast<int32_t>(type->elevation));
      }
    }
  }

  const auto &items = tile.getItems();
  if (items.empty()) {
    return false;
  }

  for (int layer = 1; layer <= 2; ++layer) {
    for (const auto &item : items) {
      if (!item) {
        continue;
      }
      const auto *type = resolveItemType(item.get(), clientData);
      if (!isDrawableOccluderType(type, clientData, techItems) ||
          classifyItemRenderLayer(type) != layer) {
        continue;
      }
      if (itemOverlapsCoveredCells(*type, pos, elevPx, scratch)) return true;
      if (type->hasElevation()) {
        elevPx = std::min(kMaxElev, elevPx + static_cast<int32_t>(type->elevation));
      }
    }
  }

  for (const auto &item : items) {
    if (!item) {
      continue;
    }
    const auto *type = resolveItemType(item.get(), clientData);
    if (!type || classifyItemRenderLayer(type) != 3) {
      continue;
    }
    if (isDrawableOccluderType(type, clientData, techItems) &&
        itemOverlapsCoveredCells(*type, pos, 0, scratch)) {
      return true;
    }
  }

  return false;
}

} // namespace

void PreviewOcclusionScratch::clear() noexcept {
  covered_cells_.clear();
  occluders.clear();
  bumpGeneration(covered_table_, covered_gen_, covered_count_);
  bumpGeneration(preview_table_, preview_gen_, preview_count_);
  bumpGeneration(visited_table_, visited_gen_, visited_count_);
}

const PreviewOcclusionScratch::CoveredCellSlot *
PreviewOcclusionScratch::findCoveredSlot(int32_t x, int32_t y,
                                         int16_t z) const noexcept {
  if (covered_table_.empty() || covered_count_ == 0) {
    return nullptr;
  }
  const uint64_t key = packWorldKey(x, y, z);
  const size_t mask = covered_table_.size() - 1;
  size_t idx = hashPackedKey(key) & mask;
  while (covered_table_[idx].gen == covered_gen_) {
    if (covered_table_[idx].key == key) {
      return &covered_table_[idx];
    }
    idx = (idx + 1) & mask;
  }
  return nullptr;
}

bool PreviewOcclusionScratch::hasCoveredCell(int32_t x, int32_t y,
                                             int16_t z) const noexcept {
  return findCoveredSlot(x, y, z) != nullptr;
}

bool PreviewOcclusionScratch::isCoveredCellOccludedBy(
    int32_t cellX, int32_t cellY, int16_t z, int32_t occluderX,
    int32_t occluderY) const noexcept {
  const auto *slot = findCoveredSlot(cellX, cellY, z);
  return slot != nullptr &&
         isStrictlyAfter(occluderX, occluderY, slot->minDiag, slot->minX);
}

void PreviewOcclusionScratch::ensureTableCapacities(
    size_t expectedPreviewTiles, size_t expectedCoveredCells) {
  const size_t previewNeed = nextPow2(expectedPreviewTiles * 2 + 1, 64);
  if (preview_table_.size() < previewNeed) {
    preview_table_.assign(previewNeed, VisitedKeySlot{});
    preview_gen_ = 1;
    preview_count_ = 0;
  }
  const size_t coveredNeed = nextPow2(expectedCoveredCells * 2 + 1, 128);
  if (covered_table_.size() < coveredNeed) {
    covered_table_.assign(coveredNeed, CoveredCellSlot{});
    covered_gen_ = 1;
    covered_count_ = 0;
  }
  const size_t visitedNeed = nextPow2(expectedCoveredCells * 4 + 1, 256);
  if (visited_table_.size() < visitedNeed) {
    visited_table_.assign(visitedNeed, VisitedKeySlot{});
    visited_gen_ = 1;
    visited_count_ = 0;
  }
}

void PreviewOcclusionScratch::upsertCoveredCell(int32_t x, int32_t y, int16_t z,
                                                int32_t orderDiag,
                                                int32_t orderX) {
  if (covered_gen_ == 0) covered_gen_ = 1;
  if ((covered_count_ + 1) * 2 >= covered_table_.size()) {
    growAndRehash(covered_table_, covered_gen_,
                  std::max<size_t>(128, covered_table_.size() * 2));
  }
  const uint64_t key = packWorldKey(x, y, z);
  const size_t mask = covered_table_.size() - 1;
  size_t idx = hashPackedKey(key) & mask;
  while (covered_table_[idx].gen == covered_gen_) {
    auto &slot = covered_table_[idx];
    if (slot.key == key) {
      if (orderDiag < slot.minDiag ||
          (orderDiag == slot.minDiag && orderX < slot.minX)) {
        slot.minDiag = orderDiag;
        slot.minX = orderX;
      }
      return;
    }
    idx = (idx + 1) & mask;
  }
  covered_table_[idx] = CoveredCellSlot{key, covered_gen_, orderDiag, orderX};
  ++covered_count_;
  covered_cells_.emplace_back(x, y, z);
}

void PreviewOcclusionScratch::markPreviewTile(int32_t x, int32_t y, int16_t z) {
  if (preview_gen_ == 0) preview_gen_ = 1;
  if ((preview_count_ + 1) * 2 >= preview_table_.size()) {
    growAndRehash(preview_table_, preview_gen_,
                  std::max<size_t>(64, preview_table_.size() * 2));
  }
  const uint64_t key = packWorldKey(x, y, z);
  const size_t mask = preview_table_.size() - 1;
  size_t idx = hashPackedKey(key) & mask;
  while (preview_table_[idx].gen == preview_gen_) {
    if (preview_table_[idx].key == key) {
      return;
    }
    idx = (idx + 1) & mask;
  }
  preview_table_[idx] = VisitedKeySlot{key, preview_gen_};
  ++preview_count_;
}

bool PreviewOcclusionScratch::isPreviewTile(int32_t x, int32_t y,
                                            int16_t z) const noexcept {
  if (preview_table_.empty() || preview_count_ == 0) {
    return false;
  }
  const uint64_t key = packWorldKey(x, y, z);
  const size_t mask = preview_table_.size() - 1;
  size_t idx = hashPackedKey(key) & mask;
  while (preview_table_[idx].gen == preview_gen_) {
    if (preview_table_[idx].key == key) {
      return true;
    }
    idx = (idx + 1) & mask;
  }
  return false;
}

bool PreviewOcclusionScratch::markVisitedIfNew(int32_t x, int32_t y,
                                               int16_t z) {
  if (visited_gen_ == 0) visited_gen_ = 1;
  if ((visited_count_ + 1) * 2 >= visited_table_.size()) {
    growAndRehash(visited_table_, visited_gen_,
                  std::max<size_t>(256, visited_table_.size() * 2));
  }
  const uint64_t key = packWorldKey(x, y, z);
  const size_t mask = visited_table_.size() - 1;
  size_t idx = hashPackedKey(key) & mask;
  while (visited_table_[idx].gen == visited_gen_) {
    if (visited_table_[idx].key == key) {
      return false;
    }
    idx = (idx + 1) & mask;
  }
  visited_table_[idx] = VisitedKeySlot{key, visited_gen_};
  ++visited_count_;
  return true;
}

ItemTileReach computeItemTileReach(const Domain::ItemDefinition &type,
                                   int32_t accumulatedElevPx) noexcept {
  constexpr int32_t kMaxElev =
      static_cast<int32_t>(Config::Rendering::MAX_TILE_ELEVATION);
  const int32_t w = std::max<int32_t>(1, type.width);
  const int32_t h = std::max<int32_t>(1, type.height);
  const int32_t elev = std::clamp(accumulatedElevPx, 0, kMaxElev);
  const int32_t offX = std::max<int32_t>(0, type.draw_offset_x) + elev;
  const int32_t offY = std::max<int32_t>(0, type.draw_offset_y) + elev;
  const int32_t extraX = (offX > 0) ? ((offX + 31) / 32) : 0;
  const int32_t extraY = (offY > 0) ? ((offY + 31) / 32) : 0;
  return ItemTileReach{
      std::min(kMaxOccluderReach, (w - 1) + extraX),
      std::min(kMaxOccluderReach, (h - 1) + extraY),
  };
}

float computeMapTileElevationPx(const Domain::ChunkedMap *map,
                                const Domain::Position &worldPos,
                                const ClientDataService *clientData,
                                const TechnicalItemRegistry *technicalItems) {
  if (!map) {
    return 0.0f;
  }
  const Domain::Tile *tile = map->getTile(worldPos);
  if (!tile) {
    return 0.0f;
  }

  constexpr float kMaxElev = Config::Rendering::MAX_TILE_ELEVATION;
  float elevPx = 0.0f;

  if (const auto *ground = tile->getGround()) {
    const auto *type = resolveItemType(ground, clientData);
    if (isDrawableOccluderType(type, clientData, technicalItems) &&
        type->hasElevation()) {
      elevPx = std::min(kMaxElev, elevPx + static_cast<float>(type->elevation));
    }
  }

  for (const auto &item : tile->getItems()) {
    if (!item) {
      continue;
    }
    const auto *type = resolveItemType(item.get(), clientData);
    if (!type || classifyItemRenderLayer(type) > 2) {
      continue;
    }
    if (isDrawableOccluderType(type, clientData, technicalItems) &&
        type->hasElevation()) {
      elevPx = std::min(kMaxElev, elevPx + static_cast<float>(type->elevation));
    }
  }
  return elevPx;
}

ItemTileReach computeCreatureTileReach(const PreviewTileData &tile,
                                       int32_t accumulatedElevPx,
                                       const ClientDataService *clientData) {
  if (!tile.creature_name.has_value()) {
    return ItemTileReach{0, 0};
  }

  // Safe lower bound for standard creatures and unloaded fallback outfits.
  ItemTileReach reach{1, 1};
  const Domain::Outfit *outfit = nullptr;
  if (tile.creature_outfit.has_value() &&
      (tile.creature_outfit->lookType > 0 ||
       tile.creature_outfit->lookItem > 0)) {
    outfit = &*tile.creature_outfit;
  } else if (clientData) {
    if (const auto *creatureType = clientData->getCreatureType(
            *tile.creature_name, tile.creature_is_npc);
        creatureType && (creatureType->outfit.lookType > 0 ||
                         creatureType->outfit.lookItem > 0)) {
      outfit = &creatureType->outfit;
    }
  }

  if (!outfit || !clientData) {
    return reach;
  }

  if (outfit->lookType == 0 && outfit->lookItem > 0) {
    const Domain::ItemType *itemType =
        clientData->getItemTypeByServerId(outfit->lookItem);
    if (!itemType) {
      itemType = clientData->getItemTypeByClientId(outfit->lookItem);
    }
    if (itemType) {
      const ItemTileReach itemReach =
          computeItemTileReach(*itemType, accumulatedElevPx);
      reach.reachX = std::max(reach.reachX, itemReach.reachX);
      reach.reachY = std::max(reach.reachY, itemReach.reachY);
    }
    return reach;
  }

  if (outfit->lookType > 0) {
    const IO::ClientItem *outfitData =
        clientData->getOutfitData(outfit->lookType);
    if (!outfitData) {
      return reach;
    }
    constexpr int32_t kMaxElev =
        static_cast<int32_t>(Config::Rendering::MAX_TILE_ELEVATION);
    const int32_t elev = std::clamp(accumulatedElevPx, 0, kMaxElev);

    auto expandBoxReach = [&](int32_t w, int32_t h, int32_t effOffX,
                              int32_t effOffY) {
      const int32_t ox = std::max<int32_t>(0, effOffX) + elev;
      const int32_t oy = std::max<int32_t>(0, effOffY) + elev;
      const int32_t extraX = (ox > 0) ? ((ox + 31) / 32) : 0;
      const int32_t extraY = (oy > 0) ? ((oy + 31) / 32) : 0;
      reach.reachX =
          std::max(reach.reachX, std::min(kMaxOccluderReach, (w - 1) + extraX));
      reach.reachY =
          std::max(reach.reachY, std::min(kMaxOccluderReach, (h - 1) + extraY));
    };

    const int32_t w = std::max<int32_t>(
        1, static_cast<int32_t>(std::max<uint8_t>(
               outfitData->width,
               outfitData->has_frame_groups ? outfitData->walk_width
                                            : uint8_t{1})));
    const int32_t h = std::max<int32_t>(
        1, static_cast<int32_t>(std::max<uint8_t>(
               outfitData->height,
               outfitData->has_frame_groups ? outfitData->walk_height
                                            : uint8_t{1})));
    const int32_t maxPatZ = static_cast<int32_t>(std::max<uint8_t>(
        outfitData->pattern_z,
        outfitData->has_frame_groups ? outfitData->walk_pattern_z
                                     : uint8_t{1}));

    if (outfit->lookMount > 0 && maxPatZ > 1) {
      if (const IO::ClientItem *mountData =
              clientData->getOutfitData(outfit->lookMount)) {
        const int32_t mw = std::max<int32_t>(
            1, static_cast<int32_t>(std::max<uint8_t>(
                   mountData->width,
                   mountData->has_frame_groups ? mountData->walk_width
                                               : uint8_t{1})));
        const int32_t mh = std::max<int32_t>(
            1, static_cast<int32_t>(std::max<uint8_t>(
                   mountData->height,
                   mountData->has_frame_groups ? mountData->walk_height
                                               : uint8_t{1})));
        const int32_t mountOx = mountData->has_offset ? mountData->offset_x : 0;
        const int32_t mountOy = mountData->has_offset ? mountData->offset_y : 0;
        // Mount draws at -2*mount_offset, rider draws at -mount_offset.
        expandBoxReach(mw, mh, 2 * mountOx, 2 * mountOy);
        expandBoxReach(w, h, mountOx, mountOy);
        return reach;
      }
    }

    const int32_t outfitOx = outfitData->has_offset ? outfitData->offset_x : 0;
    const int32_t outfitOy = outfitData->has_offset ? outfitData->offset_y : 0;
    expandBoxReach(w, h, outfitOx, outfitOy);
  }
  return reach;
}

bool itemOverlapsCoveredCells(const Domain::ItemDefinition &type,
                              const Domain::Position &tilePos,
                              int32_t accumulatedElevPx,
                              const PreviewOcclusionScratch &scratch) noexcept {
  const ItemTileReach reach = computeItemTileReach(type, accumulatedElevPx);
  for (int32_t dy = 0; dy <= reach.reachY; ++dy) {
    for (int32_t dx = 0; dx <= reach.reachX; ++dx) {
      if (scratch.isCoveredCellOccludedBy(tilePos.x - dx, tilePos.y - dy,
                                          tilePos.z, tilePos.x, tilePos.y)) {
        return true;
      }
    }
  }
  return false;
}

void collectPreviewSeOccluders(const std::vector<PreviewTileData> &tiles,
                               const Domain::Position &anchorWorldPos,
                               const Domain::ChunkedMap *map,
                               const ClientDataService *clientData,
                               PreviewOcclusionScratch &scratch,
                               const TechnicalItemRegistry *technicalItems) {
  scratch.clear();
  if (!map || !clientData || tiles.empty()) {
    return;
  }

  size_t coveredTileCount = 0;
  for (const auto &tile : tiles) {
    const int32_t worldZ =
        static_cast<int32_t>(anchorWorldPos.z) + tile.relativePosition.z;
    if (worldZ < Config::Map::MIN_FLOOR || worldZ > Config::Map::MAX_FLOOR) {
      continue;
    }
    if (!tile.items.empty() || tile.creature_name.has_value() ||
        tile.is_erase_preview) {
      ++coveredTileCount;
      if (coveredTileCount > kMaxOccluderPreviewTiles) {
        return;
      }
    }
  }
  if (coveredTileCount == 0) {
    return;
  }

  scratch.ensureTableCapacities(tiles.size(), coveredTileCount * 4);
  constexpr int32_t kMaxElev =
      static_cast<int32_t>(Config::Rendering::MAX_TILE_ELEVATION);

  for (const auto &tile : tiles) {
    const int32_t worldZ =
        static_cast<int32_t>(anchorWorldPos.z) + tile.relativePosition.z;
    if (worldZ < Config::Map::MIN_FLOOR || worldZ > Config::Map::MAX_FLOOR) {
      continue;
    }
    const int32_t px = anchorWorldPos.x + tile.relativePosition.x;
    const int32_t py = anchorWorldPos.y + tile.relativePosition.y;
    const int16_t pz = static_cast<int16_t>(worldZ);
    scratch.markPreviewTile(px, py, pz);

    if (tile.items.empty() && !tile.creature_name.has_value() &&
        !tile.is_erase_preview) {
      continue;
    }

    int32_t maxRx = 0;
    int32_t maxRy = 0;
    int32_t elevPx = 0;

    // Single-pass ItemType resolution per tile (stack-buffered, zero globals).
    struct ResolvedItem {
      const Domain::ItemDefinition *type = nullptr;
      int layer = 2;
      float elevOffset = 0.0f;
    };
    ResolvedItem stackBuf[32];
    std::vector<ResolvedItem> heapBuf;
    size_t rCount = 0;
    ResolvedItem *resolved = stackBuf;
    if (tile.items.size() > 32) {
      heapBuf.resize(tile.items.size());
      resolved = heapBuf.data();
    }
    for (const auto &item : tile.items) {
      const auto *t = item.itemId != 0 ? clientData->getItemTypeByServerId(item.itemId) : nullptr;
      if (t && isDrawableOccluderType(t, clientData, technicalItems))
        resolved[rCount++] = {t, classifyItemRenderLayer(t), item.elevationOffset};
    }
    for (int layer = 0; layer <= 2; ++layer) {
      for (size_t i = 0; i < rCount; ++i) {
        if (resolved[i].layer != layer) continue;
        const int32_t itemElev = elevPx + std::max<int32_t>(0, static_cast<int32_t>(std::lround(resolved[i].elevOffset)));
        const ItemTileReach reach = computeItemTileReach(*resolved[i].type, itemElev);
        maxRx = std::max(maxRx, reach.reachX); maxRy = std::max(maxRy, reach.reachY);
        if (resolved[i].type->hasElevation()) elevPx = std::min(kMaxElev, elevPx + static_cast<int32_t>(resolved[i].type->elevation));
      }
    }
    if (tile.creature_name.has_value()) {
      const int32_t creatureElevPx =
          (tile.items.empty() && !tile.replace_map_hooks)
              ? static_cast<int32_t>(std::lround(computeMapTileElevationPx(
                    map, {px, py, pz}, clientData, technicalItems)))
              : elevPx;
      const ItemTileReach creatureReach =
          computeCreatureTileReach(tile, creatureElevPx, clientData);
      maxRx = std::max(maxRx, creatureReach.reachX);
      maxRy = std::max(maxRy, creatureReach.reachY);
    }
    for (size_t i = 0; i < rCount; ++i) {
      if (resolved[i].layer != 3) continue;
      const ItemTileReach reach = computeItemTileReach(*resolved[i].type, 0);
      maxRx = std::max(maxRx, reach.reachX); maxRy = std::max(maxRy, reach.reachY);
    }

    const int32_t orderDiag = px + py;
    for (int32_t dy = 0; dy <= maxRy; ++dy)
      for (int32_t dx = 0; dx <= maxRx; ++dx)
        scratch.upsertCoveredCell(px - dx, py - dy, pz, orderDiag, px);
  }

  for (const auto &cell : scratch.covered_cells_) {
    bool allPreview = true;
    for (int32_t dy = 0; dy <= kMaxOccluderReach && allPreview; ++dy)
      for (int32_t dx = 0; dx <= kMaxOccluderReach; ++dx)
        if ((dx || dy) && !scratch.isPreviewTile(cell.x + dx, cell.y + dy, cell.z)) { allPreview = false; break; }
    if (allPreview) continue;
    const auto *slot = scratch.findCoveredSlot(cell.x, cell.y, cell.z);
    if (!slot) {
      continue;
    }
    const int32_t minDiag = slot->minDiag;
    const int32_t minX = slot->minX;
    for (int32_t dy = 0; dy <= kMaxOccluderReach; ++dy) {
      for (int32_t dx = 0; dx <= kMaxOccluderReach; ++dx) {
        const int32_t qx = cell.x + dx;
        const int32_t qy = cell.y + dy;
        if (!isStrictlyAfter(qx, qy, minDiag, minX) ||
            scratch.isPreviewTile(qx, qy, cell.z) ||
            !scratch.markVisitedIfNew(qx, qy, cell.z)) {
          continue;
        }
        const Domain::Position qPos{qx, qy, cell.z};
        const Domain::Tile *tile = map->getTile(qPos);
        if (!tile) {
          continue;
        }
        if (tileHasActiveOccluder(*tile, qPos, clientData, technicalItems,
                                  scratch)) {
          scratch.occluders.push_back(PreviewOccluderTile{qPos, tile});
        }
      }
    }
  }
}

} // namespace MapEditor::Services::Preview
