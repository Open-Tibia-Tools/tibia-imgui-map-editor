#include "IO/Otbm/OtbmTileAreaWriter.h"
#include "Core/FlatHashMap.h"
#include "Domain/Chunk.h"
#include "Domain/Tile.h"
#include "Domain/Zones/IZoneStore.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <compare>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <tuple>
#include <vector>

namespace MapEditor::IO::OtbmWriterDetail {
namespace {

constexpr size_t kMinParallelAreas = 16u;
constexpr size_t kWindowSlots = 64u;
constexpr size_t kInitialSlotReserve = 64u * 1024u;

struct AreaKey {
  int32_t x = 0;
  int32_t y = 0;
  int32_t z = 0;

  auto operator<=>(const AreaKey &) const noexcept = default;
};

struct AreaChunkRef {
  AreaKey key;
  const Domain::Chunk *chunk = nullptr;
};

struct ZoneOnlyPos {
  AreaKey key;
  Domain::Position pos;
};

struct TileAreaJob {
  AreaKey key;
  uint32_t chunk_begin = 0;
  uint32_t chunk_end = 0;
  uint32_t zonly_begin = 0;
  uint32_t zonly_end = 0;
  bool has_any_zones = false;
};

struct AreaIndex {
  std::vector<AreaChunkRef> chunks;
  std::vector<ZoneOnlyPos> zone_only;
  std::vector<TileAreaJob> jobs;
};

[[nodiscard]] bool isCancelled(const OtbmWriteOptions &options) {
  return options.is_cancelled && options.is_cancelled();
}

[[nodiscard]] AreaIndex buildAreaIndex(const Domain::ChunkedMap &map,
                                       const ConversionContext &ctx) {
  AreaIndex index;
  index.chunks.reserve(16384u);

  map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
    if (!chunk || chunk->isEmpty()) {
      return;
    }
    index.chunks.push_back(AreaChunkRef{
        .key = AreaKey{chunk->world_x >> 8, chunk->world_y >> 8,
                       static_cast<int32_t>(z)},
        .chunk = chunk,
    });
  });

  std::sort(index.chunks.begin(), index.chunks.end(),
            [](const AreaChunkRef &a, const AreaChunkRef &b) {
              if (a.key != b.key) {
                return a.key < b.key;
              }
              return std::tie(a.chunk->world_y, a.chunk->world_x) <
                     std::tie(b.chunk->world_y, b.chunk->world_x);
            });

  Core::FlatHashSet<Domain::Position, Domain::PositionHash> areas_with_zones;
  bool check_all_areas_for_zones = false;
  if (ctx.has_any_zones && ctx.zone_store) {
    std::vector<Domain::Position> occupied;
    ctx.zone_store->collectOccupiedPositions(occupied);
    check_all_areas_for_zones = occupied.empty();
    areas_with_zones.reserve(occupied.size() / 4u + 16u);
    for (const Domain::Position &zpos : occupied) {
      const AreaKey key{zpos.x >> 8, zpos.y >> 8, static_cast<int32_t>(zpos.z)};
      areas_with_zones.insert(
          Domain::Position{key.x, key.y, static_cast<int16_t>(key.z)});
      if (map.getTile(zpos) == nullptr) {
        index.zone_only.push_back(ZoneOnlyPos{.key = key, .pos = zpos});
      }
    }
    std::sort(index.zone_only.begin(), index.zone_only.end(),
              [](const ZoneOnlyPos &a, const ZoneOnlyPos &b) {
                if (a.key != b.key) {
                  return a.key < b.key;
                }
                return std::tie(a.pos.y, a.pos.x) < std::tie(b.pos.y, b.pos.x);
              });
  }

  size_t ci = 0;
  size_t zi = 0;
  index.jobs.reserve(index.chunks.size() / 8u + 16u);
  while (ci < index.chunks.size() || zi < index.zone_only.size()) {
    const bool take_c =
        ci < index.chunks.size() &&
        (zi >= index.zone_only.size() || index.chunks[ci].key <= index.zone_only[zi].key);
    const AreaKey key = take_c ? index.chunks[ci].key : index.zone_only[zi].key;

    const uint32_t c_begin = static_cast<uint32_t>(ci);
    while (ci < index.chunks.size() && index.chunks[ci].key == key) {
      ++ci;
    }
    const uint32_t z_begin = static_cast<uint32_t>(zi);
    while (zi < index.zone_only.size() && index.zone_only[zi].key == key) {
      ++zi;
    }
    const bool has_zones =
        check_all_areas_for_zones ||
        (!areas_with_zones.empty() &&
         areas_with_zones.contains(
             Domain::Position{key.x, key.y, static_cast<int16_t>(key.z)}));
    index.jobs.push_back(TileAreaJob{
        .key = key,
        .chunk_begin = c_begin,
        .chunk_end = static_cast<uint32_t>(ci),
        .zonly_begin = z_begin,
        .zonly_end = static_cast<uint32_t>(zi),
        .has_any_zones = has_zones,
    });
  }
  return index;
}

bool serializeTileAreaJob(const TileAreaJob &job, const AreaIndex &index,
                          NodeFileWriteHandle &out, OtbmVersion version,
                          ConversionContext &ctx, size_t &tiles_written,
                          size_t &items_written,
                          const std::atomic<bool> *cancel_flag) {
  const auto [area_x, area_y, area_z] = job.key;
  if (area_x < 0 || area_x > 255 || area_y < 0 || area_y > 255 || area_z < 0 ||
      area_z > 15) {
    for (uint32_t ci = job.chunk_begin; ci < job.chunk_end; ++ci) {
      if (cancel_flag && cancel_flag->load(std::memory_order_relaxed)) {
        return false;
      }
      const Domain::Chunk *chunk = index.chunks[ci].chunk;
      chunk->forEachTile([&](const Domain::Tile *tile) {
        if (!tile) {
          return;
        }
        const bool has_zone = job.has_any_zones && ctx.zone_store &&
                              ctx.zone_store->hasDataAt(tile->getPosition());
        if (tile->hasOtbmContent() || has_zone) {
          ++ctx.skipped_out_of_range_tiles;
        } else if (tile->hasSerializableContent()) {
          ++ctx.diagnostics.skipped_spawn_only_tiles;
        }
      });
    }
    ctx.skipped_out_of_range_tiles += (job.zonly_end - job.zonly_begin);
    return true;
  }

  bool area_opened = false;
  auto ensureAreaOpened = [&]() {
    if (!area_opened) {
      out.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
      out.writeU16(static_cast<uint16_t>(area_x * 256));
      out.writeU16(static_cast<uint16_t>(area_y * 256));
      out.writeU8(static_cast<uint8_t>(area_z));
      area_opened = true;
    }
  };

  for (uint32_t ci = job.chunk_begin; ci < job.chunk_end; ++ci) {
    if (cancel_flag && cancel_flag->load(std::memory_order_relaxed)) {
      if (area_opened) {
        out.endNode();
      }
      return false;
    }
    const Domain::Chunk *chunk = index.chunks[ci].chunk;
    chunk->forEachTile([&](const Domain::Tile *tile) {
      if (!tile) {
        return;
      }
      const Domain::Position pos = tile->getPosition();
      const bool has_zone =
          job.has_any_zones && ctx.zone_store && ctx.zone_store->hasDataAt(pos);
      if (!tile->hasOtbmContent() && !has_zone) {
        if (tile->hasSerializableContent()) {
          ++ctx.diagnostics.skipped_spawn_only_tiles;
        }
        return;
      }
      if (!isValidOtbmPosition(pos)) {
        ++ctx.skipped_out_of_range_tiles;
        return;
      }
      ensureAreaOpened();
      if (writeTile(out, pos, *tile, items_written, version, ctx, has_zone)) {
        ++tiles_written;
      }
    });
  }

  for (uint32_t zi = job.zonly_begin; zi < job.zonly_end; ++zi) {
    const Domain::Position &zpos = index.zone_only[zi].pos;
    if (!isValidOtbmPosition(zpos)) {
      ++ctx.skipped_out_of_range_tiles;
      continue;
    }
    ensureAreaOpened();
    const Domain::Tile empty_tile(zpos);
    if (writeTile(out, zpos, empty_tile, items_written, version, ctx,
                  /*has_zone_data=*/true)) {
      ++tiles_written;
    }
  }

  if (area_opened) {
    out.endNode();
  }
  return out.isOk();
}

void writeTileAreasSequential(const AreaIndex &index,
                              NodeFileWriteHandle &writer, OtbmVersion version,
                              ConversionContext &ctx, OtbmWriteResult &result,
                              const OtbmWriteOptions &options,
                              const OtbmWriteProgressCallback &progress) {
  const size_t total_areas = index.jobs.size();
  int last_percent = 10;
  for (size_t i = 0; i < total_areas; ++i) {
    if (isCancelled(options)) {
      result.error = "Cancelled";
      return;
    }
    if (!writer.isOk()) {
      return;
    }
    (void)serializeTileAreaJob(index.jobs[i], index, writer, version, ctx,
                               result.tiles_written, result.items_written,
                               nullptr);
    if (progress && total_areas > 0u) {
      const int pct =
          10 + static_cast<int>(80.0 * static_cast<double>(i + 1u) /
                                static_cast<double>(total_areas));
      if (pct > last_percent) {
        last_percent = pct;
        progress(pct, "Writing tiles...");
      }
    }
  }
}

void writeTileAreasParallel(const AreaIndex &index, NodeFileWriteHandle &writer,
                            OtbmVersion version, ConversionContext &ctx,
                            OtbmWriteResult &result,
                            const OtbmWriteOptions &options,
                            const OtbmWriteProgressCallback &progress) {
  const size_t total_areas = index.jobs.size();
  const size_t hw = std::max<size_t>(1u, std::thread::hardware_concurrency());
  const size_t max_workers = options.compress_gzip
                                 ? std::clamp<size_t>(hw / 2u, 2u, 6u)
                                 : std::clamp<size_t>(hw, 2u, 12u);
  const size_t num_workers = std::min(max_workers, total_areas / 4u);

  struct AreaSlot {
    NodeFileWriteHandle buf{NodeFileWriteHandle::NoHeaderTag{},
                            kInitialSlotReserve};
    ConversionContext ctx;
    size_t tiles_written = 0;
    size_t items_written = 0;
    bool ready = false;
  };

  std::array<AreaSlot, kWindowSlots> slots;
  std::mutex window_mutex;
  std::condition_variable cv_workers;
  std::condition_variable cv_drain;
  std::atomic<bool> cancel_flag{false};
  size_t next_claim_idx = 0;
  size_t next_drain_idx = 0;
  bool stop = false;
  bool worker_failed = false;

  auto workerFn = [&]() {
    while (true) {
      size_t idx = 0;
      {
        std::unique_lock<std::mutex> lock(window_mutex);
        cv_workers.wait(lock, [&]() {
          return stop || next_claim_idx >= total_areas ||
                 next_claim_idx < next_drain_idx + kWindowSlots;
        });
        if (stop || next_claim_idx >= total_areas) {
          return;
        }
        idx = next_claim_idx++;
      }

      AreaSlot &slot = slots[idx % kWindowSlots];
      slot.buf.resetBuffered();
      slot.ctx.resetCountersFrom(ctx);
      slot.tiles_written = 0;
      slot.items_written = 0;

      const bool ok = serializeTileAreaJob(
          index.jobs[idx], index, slot.buf, version, slot.ctx,
          slot.tiles_written, slot.items_written, &cancel_flag);
      {
        std::lock_guard<std::mutex> lock(window_mutex);
        if (!ok && !cancel_flag.load(std::memory_order_relaxed)) {
          worker_failed = true;
          stop = true;
          cv_workers.notify_all();
        }
        slot.ready = true;
      }
      cv_drain.notify_one();
    }
  };

  std::vector<std::thread> workers;
  workers.reserve(num_workers);
  for (size_t w = 0; w < num_workers; ++w) {
    workers.emplace_back(workerFn);
  }

  auto stopAndJoin = [&]() {
    cancel_flag.store(true, std::memory_order_relaxed);
    {
      std::lock_guard<std::mutex> lock(window_mutex);
      stop = true;
    }
    cv_workers.notify_all();
    for (auto &t : workers) {
      if (t.joinable()) {
        t.join();
      }
    }
  };

  int last_percent = 10;
  for (size_t drain_idx = 0; drain_idx < total_areas; ++drain_idx) {
    if (isCancelled(options)) {
      stopAndJoin();
      result.error = "Cancelled";
      return;
    }

    AreaSlot &slot = slots[drain_idx % kWindowSlots];
    {
      std::unique_lock<std::mutex> lock(window_mutex);
      cv_drain.wait(lock, [&]() { return slot.ready || worker_failed; });
      if (worker_failed && !slot.ready) {
        stopAndJoin();
        return;
      }
    }

    const bool write_ok = writer.writePreEscapedBytes(slot.buf.getBuffer());
    result.tiles_written += slot.tiles_written;
    result.items_written += slot.items_written;
    ctx.mergeCountersFrom(slot.ctx);

    {
      std::lock_guard<std::mutex> lock(window_mutex);
      slot.ready = false;
      next_drain_idx = drain_idx + 1u;
    }
    cv_workers.notify_one();

    if (!write_ok) {
      stopAndJoin();
      return;
    }

    if (progress && total_areas > 0u) {
      const int pct =
          10 + static_cast<int>(80.0 * static_cast<double>(drain_idx + 1u) /
                                static_cast<double>(total_areas));
      if (pct > last_percent) {
        last_percent = pct;
        progress(pct, "Writing tiles...");
      }
    }
  }

  stopAndJoin();
}

} // namespace

void writeTileAreas(NodeFileWriteHandle &writer, const Domain::ChunkedMap &map,
                    OtbmVersion version, ConversionContext &ctx,
                    OtbmWriteResult &result, const OtbmWriteOptions &options,
                    const OtbmWriteProgressCallback &progress) {
  if (progress) {
    progress(10, "Writing tile areas...");
  }

  const AreaIndex index = buildAreaIndex(map, ctx);
  if (index.jobs.size() < kMinParallelAreas) {
    writeTileAreasSequential(index, writer, version, ctx, result, options,
                             progress);
  } else {
    writeTileAreasParallel(index, writer, version, ctx, result, options,
                           progress);
  }
}

} // namespace MapEditor::IO::OtbmWriterDetail
