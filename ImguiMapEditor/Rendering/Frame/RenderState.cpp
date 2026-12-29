#include "Rendering/Frame/RenderState.h"
#include "Domain/Chunk.h"
#include "Domain/Position.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

RenderState::RenderState(Services::ClientDataService* client_data) {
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
    invalidate_chunk_keys_scratch_.clear();
    uint64_t last_key = 0u;
    bool has_last = false;
    for (const auto& position : positions) {
        const int32_t cx = Domain::floorDivChunk(position.x);
        const int32_t cy = Domain::floorDivChunk(position.y);
        const uint64_t key = Domain::packChunkKey(cx, cy, position.z);
        if (has_last && key == last_key) {
            continue;
        }
        last_key = key;
        has_last = true;
        if (invalidate_chunk_keys_scratch_.insert(key)) {
            invalidate_chunks_scratch_.push_back(
                Domain::ChunkCoord{cx, cy, position.z});
        }
    }

    invalidateChunks(invalidate_chunks_scratch_);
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
