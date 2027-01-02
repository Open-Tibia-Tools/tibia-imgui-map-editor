#include "Services/Tooltips/MapCardCache.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Zones/IZoneStore.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <vector>

namespace MapEditor::Services::Tooltips {
namespace {

constexpr int32_t kMinCoord = 0;
constexpr int32_t kMaxCoord = 65535;

[[nodiscard]] bool
zoomTiersEquivalent(Core::Tooltips::MapCardZoomTier a,
                    Core::Tooltips::MapCardZoomTier b,
                    bool varies_item_container) noexcept {
  if (a == b) {
    return true;
  }
  if (varies_item_container || a == Core::Tooltips::MapCardZoomTier::Hidden ||
      b == Core::Tooltips::MapCardZoomTier::Hidden) {
    return false;
  }
  using Tier = Core::Tooltips::MapCardZoomTier;
  return (a == Tier::Macro) == (b == Tier::Macro);
}

[[nodiscard]] bool cardOrderLess(const MapCardEntry &a,
                                 const MapCardEntry &b) noexcept {
  if (a.anchor.z != b.anchor.z) {
    return a.anchor.z < b.anchor.z;
  }
  if (a.anchor.y != b.anchor.y) {
    return a.anchor.y < b.anchor.y;
  }
  if (a.anchor.x != b.anchor.x) {
    return a.anchor.x < b.anchor.x;
  }
  if (a.sort_priority != b.sort_priority) {
    return a.sort_priority < b.sort_priority;
  }
  return a.collection_order < b.collection_order;
}

} // namespace

bool MapCardCache::EpochSnapshot::matchesMask(const EpochSnapshot &other,
                                              uint32_t mask) const noexcept {
  if (hasInvalidationFlag(mask, MapCardInvalidation::ChunkTiles)) {
    if (floor_content_version != other.floor_content_version ||
        floor_overflow_version != other.floor_overflow_version) {
      return false;
    }
  }
  if (hasInvalidationFlag(mask, MapCardInvalidation::Houses) &&
      houses_epoch != other.houses_epoch) {
    return false;
  }
  if (hasInvalidationFlag(mask, MapCardInvalidation::Towns) &&
      towns_epoch != other.towns_epoch) {
    return false;
  }
  if (hasInvalidationFlag(mask, MapCardInvalidation::Waypoints) &&
      waypoints_epoch != other.waypoints_epoch) {
    return false;
  }
  if (hasInvalidationFlag(mask, MapCardInvalidation::Zones) &&
      zones_epoch != other.zones_epoch) {
    return false;
  }
  if (hasInvalidationFlag(mask, MapCardInvalidation::ClientCatalog) &&
      catalog_epoch != other.catalog_epoch) {
    return false;
  }
  return true;
}

MapCardCache::EpochSnapshot
MapCardCache::captureEpochs(const Domain::ChunkedMap &map,
                            const ClientDataService *client_data,
                            int16_t floor) noexcept {
  const auto *zone_store = map.getZoneStore();
  return EpochSnapshot{
      .floor_content_version = map.getFloorContentVersion(floor),
      .floor_overflow_version = map.getFloorOverflowContentVersion(floor),
      .houses_epoch = map.getHousesEpoch(),
      .towns_epoch = map.getTownsEpoch(),
      .waypoints_epoch = map.getWaypointsEpoch(),
      .zones_epoch = zone_store ? zone_store->getMutationEpoch() : 0u,
      .catalog_epoch = client_data ? client_data->getCatalogEpoch() : 0u,
  };
}

MapCardRegion MapCardCache::expandRegion(const MapCardRegion &vp) noexcept {
  const int32_t min_x = std::min(vp.min_x, vp.max_x);
  const int32_t max_x = std::max(vp.min_x, vp.max_x);
  const int32_t min_y = std::min(vp.min_y, vp.max_y);
  const int32_t max_y = std::max(vp.min_y, vp.max_y);
  return MapCardRegion{
      .floor = vp.floor,
      .min_x = std::max<int32_t>(kMinCoord, min_x - kRegionMarginTiles),
      .min_y = std::max<int32_t>(kMinCoord, min_y - kRegionMarginTiles),
      .max_x = std::min<int32_t>(kMaxCoord, max_x + kRegionMarginTiles),
      .max_y = std::min<int32_t>(kMaxCoord, max_y + kRegionMarginTiles),
  };
}

void MapCardCache::clear() noexcept {
  cached_map_ = nullptr;
  cached_client_data_ = nullptr;
  cached_registry_epoch_ = 0;
  cached_floor_ = -1;
  cached_zoom_tier_ = Core::Tooltips::MapCardZoomTier::Hidden;
  cached_enabled_mask_ = 0;
  cached_filter_state_ = {};
  cached_region_ = {};
  region_valid_ = false;
  chunk_scratch_.clear();
  provider_regions_.clear();
  chunk_cards_.clear();
  assembled_cards_.clear();
}

void MapCardCache::resetForContextChange(
    const Domain::ChunkedMap *map, const ClientDataService *client_data,
    uint64_t registry_epoch, int16_t floor,
    Core::Tooltips::MapCardZoomTier zoom_tier) {
  const bool hard_reset =
      (cached_map_ != map || cached_client_data_ != client_data ||
       cached_registry_epoch_ != registry_epoch || cached_floor_ != floor);
  if (hard_reset) {
    chunk_cards_.clear();
    for (auto &pr : provider_regions_) {
      pr.valid = false;
      pr.cards.clear();
    }
    region_valid_ = false;
  }
  cached_map_ = map;
  cached_client_data_ = client_data;
  cached_registry_epoch_ = registry_epoch;
  cached_floor_ = floor;
  cached_zoom_tier_ = zoom_tier;
}

void MapCardCache::pruneChunkCacheIfNeeded() {
  if (chunk_cards_.size() <= kMaxCachedChunks) {
    return;
  }
  struct StaleChunkEntry {
    ChunkCacheKey key;
    uint64_t last_used_frame = 0;
  };
  std::vector<StaleChunkEntry> stale;
  stale.reserve(chunk_cards_.size());
  chunk_cards_.forEach(
      [this, &stale](const ChunkCacheKey &key,
                     const CachedChunkCards &entry) {
        if (entry.last_used_frame != frame_counter_) {
          stale.push_back(StaleChunkEntry{
              .key = key,
              .last_used_frame = entry.last_used_frame,
          });
        }
      });
  std::sort(stale.begin(), stale.end(),
            [](const StaleChunkEntry &a, const StaleChunkEntry &b) {
              return a.last_used_frame < b.last_used_frame;
            });
  const size_t excess = chunk_cards_.size() - kMaxCachedChunks;
  const size_t to_erase = std::min(stale.size(), excess);
  for (size_t i = 0u; i < to_erase; ++i) {
    chunk_cards_.erase(stale[i].key);
  }
}

std::span<const MapCardEntry> MapCardCache::ensureRegion(
    const MapCardRegistry &registry, const Domain::ChunkedMap &map,
    const ClientDataService *client_data, const ViewSettings &view_settings,
    const MapCardRuntimeFlags &flags, const MapCardRegion &viewport_region,
    Core::Tooltips::MapCardZoomTier zoom_tier) {
  const uint64_t enabled_mask =
      registry.computeEnabledMask(map, view_settings, flags, zoom_tier);
  if (enabled_mask == 0u || flags.show_as_minimap ||
      zoom_tier == Core::Tooltips::MapCardZoomTier::Hidden) {
    assembled_cards_.clear();
    cached_enabled_mask_ = 0u;
    region_valid_ = false;
    return {};
  }

  ++frame_counter_;
  const uint64_t reg_epoch = registry.getRegistryEpoch();
  const bool tier_changed = (cached_zoom_tier_ != zoom_tier);
  resetForContextChange(&map, client_data, reg_epoch, viewport_region.floor,
                        zoom_tier);

  const auto &providers = registry.getProviders();
  if (provider_regions_.size() != providers.size()) {
    provider_regions_.resize(providers.size());
    region_valid_ = false;
  }

  const bool region_miss =
      !region_valid_ || !cached_region_.containsRegion(viewport_region);
  const bool mask_changed = (cached_enabled_mask_ != enabled_mask);
  const bool filter_changed =
      (cached_filter_state_ != view_settings.map_card_filters);
  const EpochSnapshot epochs =
      captureEpochs(map, client_data, viewport_region.floor);

  MapCardRegion target_region =
      region_miss ? expandRegion(viewport_region) : cached_region_;
  bool any_dirty = region_miss || mask_changed || tier_changed || filter_changed;

  chunk_scratch_.clear();
  bool chunks_loaded = false;
  auto ensureVisibleChunks = [&]() {
    if (!chunks_loaded) {
      map.getVisibleChunks(target_region.min_x, target_region.min_y,
                           target_region.max_x, target_region.max_y,
                           target_region.floor, chunk_scratch_);
      chunks_loaded = true;
    }
  };

  const size_t limit = std::min<size_t>(providers.size(), 64u);
  for (size_t i = 0u; i < limit; ++i) {
    if ((enabled_mask & (uint64_t{1} << i)) == 0u || !providers[i]) {
      continue;
    }
    const IMapCardProvider &provider = *providers[i];
    const uint32_t non_chunk_mask =
        provider.invalidationMask() &
        ~static_cast<uint32_t>(MapCardInvalidation::ChunkTiles);

    if (provider.isChunkLocal()) {
      ensureVisibleChunks();
      for (const Domain::Chunk *chunk : chunk_scratch_) {
        if (!chunk) {
          continue;
        }
        const ChunkCacheKey key{
            .provider_index = i,
            .chunk_key = Domain::packChunkKey(
                Domain::floorDivChunk(chunk->world_x),
                Domain::floorDivChunk(chunk->world_y), target_region.floor),
        };
        auto &entry = chunk_cards_[key];
        const bool up_to_date =
            entry.last_used_frame != 0u &&
            entry.content_version == chunk->getContentVersion() &&
            zoomTiersEquivalent(entry.zoom_tier, zoom_tier,
                                provider.variesBetweenItemAndContainerTier()) &&
            entry.epochs.matchesMask(epochs, non_chunk_mask);
        entry.last_used_frame = frame_counter_;
        if (!up_to_date) {
          any_dirty = true;
          entry.cards.clear();
          const MapCardCollectContext ctx{
              .map = map,
              .client_data = client_data,
              .view_settings = view_settings,
              .flags = flags,
              .region = target_region,
              .zoom_tier = zoom_tier,
              .visible_chunks = {},
              .out_cards = entry.cards,
          };
          provider.collectChunk(*chunk, ctx);
          entry.content_version = chunk->getContentVersion();
          entry.epochs = epochs;
          entry.zoom_tier = zoom_tier;
          ++chunk_rebuild_count_;
        }
      }
      continue;
    }

    CachedProviderRegion &pr = provider_regions_[i];
    const uint32_t inv_mask = provider.invalidationMask();
    const bool valid =
        pr.valid && pr.region == target_region &&
        zoomTiersEquivalent(pr.zoom_tier, zoom_tier,
                            provider.variesBetweenItemAndContainerTier()) &&
        pr.epochs.matchesMask(epochs, inv_mask);
    if (!valid) {
      any_dirty = true;
      pr.cards.clear();
      ensureVisibleChunks();
      const MapCardCollectContext ctx{
          .map = map,
          .client_data = client_data,
          .view_settings = view_settings,
          .flags = flags,
          .region = target_region,
          .zoom_tier = zoom_tier,
          .visible_chunks = chunk_scratch_,
          .out_cards = pr.cards,
      };
      provider.collect(ctx);
      pr.region = target_region;
      pr.epochs = epochs;
      pr.zoom_tier = zoom_tier;
      pr.valid = true;
      ++provider_rebuild_count_;
    }
  }

  if (!any_dirty) {
    return assembled_cards_;
  }

  assembled_cards_.clear();
  uint32_t order = 0u;
  auto appendCards = [&](const std::vector<MapCardEntry> &src,
                         bool filter_region) {
    for (const MapCardEntry &c : src) {
      if (filter_region && !target_region.contains(c.anchor)) {
        continue;
      }
      if (!view_settings.map_card_filters.isSlotEnabled(c.filter_slot)) {
        continue;
      }
      assembled_cards_.push_back(c);
      assembled_cards_.back().collection_order = order++;
    }
  };

  for (size_t i = 0u; i < limit; ++i) {
    if ((enabled_mask & (uint64_t{1} << i)) == 0u || !providers[i]) {
      continue;
    }
    if (providers[i]->isChunkLocal()) {
      ensureVisibleChunks();
      for (const Domain::Chunk *chunk : chunk_scratch_) {
        if (!chunk) {
          continue;
        }
        const ChunkCacheKey key{
            .provider_index = i,
            .chunk_key = Domain::packChunkKey(
                Domain::floorDivChunk(chunk->world_x),
                Domain::floorDivChunk(chunk->world_y), target_region.floor),
        };
        if (const auto *entry = chunk_cards_.find(key)) {
          appendCards(entry->cards, true);
        }
      }
    } else {
      appendCards(provider_regions_[i].cards, false);
    }
  }

  std::sort(assembled_cards_.begin(), assembled_cards_.end(), cardOrderLess);
  pruneChunkCacheIfNeeded();
  cached_region_ = target_region;
  cached_enabled_mask_ = enabled_mask;
  cached_filter_state_ = view_settings.map_card_filters;
  region_valid_ = true;
  ++assemble_count_;
  return assembled_cards_;
}

} // namespace MapEditor::Services::Tooltips
