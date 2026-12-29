#include "Rendering/Frame/RenderState.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <tuple>
#include <utility>

namespace MapEditor::Rendering {

namespace {

int32_t floorDiv(int32_t value, int32_t divisor) {
    if (value >= 0) {
        return value / divisor;
    }
    return -static_cast<int32_t>((-static_cast<int64_t>(value) + divisor - 1) /
                                 divisor);
}

} // namespace

RenderState::RenderState(Services::ClientDataService* client_data,
                         std::filesystem::path /*shader_directory*/) {
    light_manager = std::make_unique<LightManager>(client_data);
}

RenderState::~RenderState() { releaseGpuResources(); }

bool RenderState::ensureGpuInitialized(GpuDevice& device,
                                       GpuPipelineCache& pipelines) {
    if (!device.isValid() || !pipelines.isInitialized()) {
        return false;
    }
    if (chunk_cache.getGpuDevice() != &device) {
        chunk_cache.setGpuDevice(&device);
    }
    if (light_manager && !light_manager->isInitialized()) {
        if (!light_manager->initialize(device, pipelines)) {
            spdlog::warn("Failed to initialize LightManager for RenderState");
            return false;
        }
    }
    return true;
}

void RenderState::releaseGpuResources() noexcept {
    chunk_cache.setGpuDevice(nullptr);
    if (light_manager) {
        light_manager->shutdown();
    }
}

void RenderState::invalidateAll() {
    chunk_cache.invalidateAll();
    if (light_manager) {
        light_manager->invalidateAll();
    }
    overlay_collector.clear();
}

void RenderState::invalidateChunk(int32_t chunk_x, int32_t chunk_y, int8_t floor) {
    chunk_cache.invalidate(chunk_x, chunk_y, floor);
}

void RenderState::invalidateLight(int32_t x, int32_t y) {
    if (light_manager) {
        light_manager->invalidateTile(x, y);
    }
}

void RenderState::invalidateTiles(std::span<const Domain::Position> positions) {
    if (positions.empty()) {
        return;
    }

    invalidate_chunks_scratch_.clear();
    if (invalidate_chunks_scratch_.capacity() < positions.size()) {
        invalidate_chunks_scratch_.reserve(positions.size());
    }

    for (const auto& position : positions) {
        invalidate_chunks_scratch_.push_back(InvalidateChunkKey{
            .x = floorDiv(position.x, Domain::Chunk::SIZE),
            .y = floorDiv(position.y, Domain::Chunk::SIZE),
            .z = static_cast<int8_t>(position.z)});
    }

    auto keyLess = [](const InvalidateChunkKey& a,
                      const InvalidateChunkKey& b) noexcept {
        return std::tie(a.z, a.y, a.x) < std::tie(b.z, b.y, b.x);
    };
    auto keyEq = [](const InvalidateChunkKey& a,
                    const InvalidateChunkKey& b) noexcept {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    };

    std::sort(invalidate_chunks_scratch_.begin(),
              invalidate_chunks_scratch_.end(), keyLess);
    const auto unique_end = std::unique(invalidate_chunks_scratch_.begin(),
                                        invalidate_chunks_scratch_.end(), keyEq);

    for (auto it = invalidate_chunks_scratch_.begin(); it != unique_end; ++it) {
        invalidateChunk(it->x, it->y, it->z);
        if (light_manager) {
            light_manager->invalidateChunk(it->x, it->y, it->z);
        }
    }
}

void RenderState::invalidateChunks(
    std::span<const Domain::ChunkCoord> chunks) {
    if (chunks.empty()) {
        return;
    }

    for (const auto& coord : chunks) {
        const auto floor = static_cast<int8_t>(coord.z);
        invalidateChunk(coord.x, coord.y, floor);
        if (light_manager) {
            light_manager->invalidateChunk(coord.x, coord.y, floor);
        }
    }
}

} // namespace MapEditor::Rendering
