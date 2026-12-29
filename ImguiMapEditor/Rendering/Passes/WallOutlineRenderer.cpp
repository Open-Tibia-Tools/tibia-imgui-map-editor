#include "Rendering/Passes/WallOutlineRenderer.h"

#include "Core/Config.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

WallOutlineRenderer::WallOutlineRenderer(
    Services::ClientDataService *client_data,
    std::filesystem::path shader_directory)
    : client_data_(client_data),
      shader_directory_(std::move(shader_directory)) {}

bool WallOutlineRenderer::initialize(GpuDevice &device,
                                     GpuPipelineCache &pipelines) {
  shutdown();
  if (!device.isValid() || !pipelines.isInitialized()) {
    return false;
  }
  device_ = &device;
  pipelines_ = &pipelines;
  initialized_ = true;
  spdlog::debug("WallOutlineRenderer initialized");
  return true;
}

void WallOutlineRenderer::shutdown() noexcept {
  quad_vbo_.reset();
  gpu_capacity_bytes_ = 0;
  vertex_count_ = 0;
  visible_this_frame_ = false;
  pipelines_ = nullptr;
  device_ = nullptr;
  initialized_ = false;
  last_floor_ = -128;
}

bool WallOutlineRenderer::ensureBufferCapacity(uint32_t byte_size) {
  if (device_ == nullptr || !device_->isValid() || byte_size == 0u) {
    return false;
  }
  if (quad_vbo_.isValid() && byte_size <= gpu_capacity_bytes_) {
    return true;
  }
  const uint32_t alloc_bytes =
      std::max(byte_size, std::max<uint32_t>(4096u, gpu_capacity_bytes_ * 2u));
  SDL_GPUBufferCreateInfo buf_info{};
  buf_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
  buf_info.size = alloc_bytes;

  GpuBuffer created(device_->handle(),
                    SDL_CreateGPUBuffer(device_->handle(), &buf_info));
  if (!created) {
    spdlog::error("WallOutlineRenderer: SDL_CreateGPUBuffer failed: {}",
                  SDL_GetError());
    return false;
  }
  quad_vbo_ = std::move(created);
  gpu_capacity_bytes_ = alloc_bytes;
  return true;
}

bool WallOutlineRenderer::isBlockingGround(const Domain::ItemType &type) const {
  return type.isBlockingGround();
}

bool WallOutlineRenderer::isWallItem(const Domain::ItemType &type) const {
  return type.isWall();
}

bool WallOutlineRenderer::tileHasWall(const Domain::ChunkedMap &map, int x,
                                      int y, int z) const {
  const Domain::Tile *tile = map.getTile(x, y, static_cast<int16_t>(z));
  if (!tile) {
    return false;
  }

  for (const auto &item : tile->getItems()) {
    const Domain::ItemType *type = item->getType();
    if (!type && client_data_) {
      type = client_data_->getItemTypeByServerId(item->getServerId());
    }
    if (type && isWallItem(*type)) {
      return true;
    }
  }
  return false;
}

void WallOutlineRenderer::addQuad(float x, float y, float w, float h, float r,
                                  float g, float b, float a) {
  quad_vertices_.insert(quad_vertices_.end(), {
                                                  x, y, r, g, b, a,
                                                  x + w, y, r, g, b, a,
                                                  x + w, y + h, r, g, b, a,
                                                  x, y, r, g, b, a,
                                                  x + w, y + h, r, g, b, a,
                                                  x, y + h, r, g, b, a,
                                              });
}

void WallOutlineRenderer::addLineQuad(float x1, float y1, float x2, float y2,
                                      float thickness, float r, float g,
                                      float b, float a) {
  const float dx = x2 - x1;
  const float dy = y2 - y1;
  const float len = std::hypot(dx, dy);
  if (len <= 0.0f || thickness <= 0.0f) {
    return;
  }

  const float half_w = thickness * 0.5f;
  const float nx = (-dy / len) * half_w;
  const float ny = (dx / len) * half_w;

  const float x0a = x1 + nx;
  const float y0a = y1 + ny;
  const float x1a = x2 + nx;
  const float y1a = y2 + ny;
  const float x1b = x2 - nx;
  const float y1b = y2 - ny;
  const float x0b = x1 - nx;
  const float y0b = y1 - ny;

  quad_vertices_.insert(quad_vertices_.end(), {
                                                  x0a, y0a, r, g, b, a,
                                                  x1a, y1a, r, g, b, a,
                                                  x1b, y1b, r, g, b, a,
                                                  x0a, y0a, r, g, b, a,
                                                  x1b, y1b, r, g, b, a,
                                                  x0b, y0b, r, g, b, a,
                                              });
}

void WallOutlineRenderer::collectData(const Domain::ChunkedMap &map,
                                      int start_x, int start_y, int end_x,
                                      int end_y, int floor_z,
                                      float floor_offset) {
  quad_vertices_.clear();

  if (!client_data_) {
    return;
  }

  quad_vertices_.reserve(Config::Performance::WALL_VERTICES_RESERVE);

  std::vector<Domain::Chunk *> visible_chunks;
  map.getVisibleChunks(start_x, start_y, end_x - 1, end_y - 1,
                       static_cast<int16_t>(floor_z), visible_chunks);

  auto checkWall = [&](const Domain::Tile *tile) -> bool {
    if (!tile) {
      return false;
    }
    for (const auto &item : tile->getItems()) {
      const Domain::ItemType *type = item->getType();
      if (!type && client_data_) {
        type = client_data_->getItemTypeByServerId(item->getServerId());
      }
      if (type && isWallItem(*type)) {
        return true;
      }
    }
    return false;
  };

  for (const Domain::Chunk *chunk : visible_chunks) {
    const int min_lx = std::max(0, start_x - chunk->world_x);
    const int max_lx = std::min(Domain::Chunk::SIZE, end_x - chunk->world_x);
    const int min_ly = std::max(0, start_y - chunk->world_y);
    const int max_ly = std::min(Domain::Chunk::SIZE, end_y - chunk->world_y);

    for (int ly = min_ly; ly < max_ly; ++ly) {
      for (int lx = min_lx; lx < max_lx; ++lx) {
        const Domain::Tile *tile = chunk->getTileUnsafe(lx, ly);
        if (!checkWall(tile)) {
          continue;
        }

        const int x = chunk->world_x + lx;
        const int y = chunk->world_y + ly;
        const float center_x = x * TILE_SIZE - floor_offset + TILE_SIZE * 0.5f;
        const float center_y = y * TILE_SIZE - floor_offset + TILE_SIZE * 0.5f;

        const bool east_wall =
            (lx + 1 < Domain::Chunk::SIZE)
                ? checkWall(chunk->getTileUnsafe(lx + 1, ly))
                : tileHasWall(map, x + 1, y, floor_z);
        if (east_wall) {
          addLineQuad(center_x, center_y, center_x + TILE_SIZE, center_y,
                      Config::Rendering::WALL_OUTLINE_WIDTH, YELLOW_R, YELLOW_G,
                      YELLOW_B, YELLOW_A);
        }

        const bool south_wall =
            (ly + 1 < Domain::Chunk::SIZE)
                ? checkWall(chunk->getTileUnsafe(lx, ly + 1))
                : tileHasWall(map, x, y + 1, floor_z);
        if (south_wall) {
          addLineQuad(center_x, center_y, center_x, center_y + TILE_SIZE,
                      Config::Rendering::WALL_OUTLINE_WIDTH, YELLOW_R, YELLOW_G,
                      YELLOW_B, YELLOW_A);
        }
      }
    }
  }
}

void WallOutlineRenderer::prepare(SDL_GPUCopyPass *copy_pass,
                                  GpuStagingRing &staging,
                                  const RenderContext &context) {
  visible_this_frame_ = false;
  if (!initialized_ || !context.view_settings ||
      !context.view_settings->show_wall_outline) {
    return;
  }

  const float floor_offset = FloorIterator::getFloorOffset(
      context.current_floor, context.current_floor);
  const auto &map = context.map;
  const int start_x = context.visible_bounds.start_x;
  const int start_y = context.visible_bounds.start_y;
  const int end_x = context.visible_bounds.end_x;
  const int end_y = context.visible_bounds.end_y;
  const int floor_z = context.current_floor;

  const bool cache_valid =
      (map.getRevision() == last_revision_) && (floor_z == last_floor_) &&
      (start_x == last_start_x_) && (start_y == last_start_y_) &&
      (end_x == last_end_x_) && (end_y == last_end_y_) &&
      (floor_offset == last_floor_offset_) &&
      (vertex_count_ == 0u || quad_vbo_.isValid());

  if (!cache_valid) {
    collectData(map, start_x, start_y, end_x, end_y, floor_z, floor_offset);
    vertex_count_ = static_cast<uint32_t>(quad_vertices_.size() / 6u);

    if (vertex_count_ > 0u) {
      if (copy_pass == nullptr) {
        return;
      }
      const uint64_t bytes64 =
          static_cast<uint64_t>(quad_vertices_.size()) * sizeof(float);
      if (bytes64 > UINT32_MAX) {
        vertex_count_ = 0;
        return;
      }
      const uint32_t byte_size = static_cast<uint32_t>(bytes64);
      if (!ensureBufferCapacity(byte_size)) {
        vertex_count_ = 0;
        return;
      }
      const GpuStagingRing::Allocation alloc = staging.allocate(byte_size, 16u);
      if (!alloc.isValid()) {
        vertex_count_ = 0;
        return;
      }
      std::memcpy(alloc.cpu_ptr, quad_vertices_.data(), byte_size);

      const SDL_GPUTransferBufferLocation src{
          .transfer_buffer = alloc.transfer_buffer,
          .offset = alloc.offset,
      };
      const SDL_GPUBufferRegion dst{
          .buffer = quad_vbo_.get(),
          .offset = 0u,
          .size = byte_size,
      };
      SDL_UploadToGPUBuffer(copy_pass, &src, &dst, false);
    }

    last_revision_ = map.getRevision();
    last_floor_ = floor_z;
    last_start_x_ = start_x;
    last_start_y_ = start_y;
    last_end_x_ = end_x;
    last_end_y_ = end_y;
    last_floor_offset_ = floor_offset;
  }

  visible_this_frame_ = (vertex_count_ > 0u && quad_vbo_.isValid());
}

void WallOutlineRenderer::record(SDL_GPUCommandBuffer *cmd,
                                 SDL_GPURenderPass *render_pass,
                                 SDL_GPUTextureFormat target_format,
                                 const glm::mat4 &mvp) const {
  if (!initialized_ || cmd == nullptr || render_pass == nullptr ||
      target_format == SDL_GPU_TEXTUREFORMAT_INVALID || !visible_this_frame_ ||
      vertex_count_ == 0u || !quad_vbo_.isValid()) {
    return;
  }

  SDL_GPUGraphicsPipeline *pso =
      pipelines_->getOrCreate(PipelineId::ColorOverlay, target_format);
  if (pso == nullptr) {
    return;
  }

  SDL_BindGPUGraphicsPipeline(render_pass, pso);
  SDL_PushGPUVertexUniformData(cmd, 0u, &mvp, sizeof(mvp));

  const SDL_GPUBufferBinding vb_binding{
      .buffer = quad_vbo_.get(),
      .offset = 0u,
  };
  SDL_BindGPUVertexBuffers(render_pass, 0u, &vb_binding, 1u);
  SDL_DrawGPUPrimitives(render_pass, vertex_count_, 1u, 0u, 0u);
}

void WallOutlineRenderer::record(SDL_GPURenderPass *render_pass,
                                 SDL_GPUTextureFormat target_format,
                                 const glm::mat4 &mvp,
                                 SDL_GPUCommandBuffer *cmd) const {
  record(cmd, render_pass, target_format, mvp);
}

} // namespace MapEditor::Rendering
