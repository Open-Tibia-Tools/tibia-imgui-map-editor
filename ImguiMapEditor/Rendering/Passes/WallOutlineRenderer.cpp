#include "Rendering/Passes/WallOutlineRenderer.h"
#include "Core/Config.h"
#include "Rendering/Core/GLOffset.h"
#include "Rendering/Resources/ShaderLoader.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <glad/glad.h>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor {
namespace Rendering {

WallOutlineRenderer::WallOutlineRenderer(
    Services::ClientDataService *client_data,
    std::filesystem::path shader_directory)
    : client_data_(client_data),
      shader_directory_(std::move(shader_directory)) {}

WallOutlineRenderer::~WallOutlineRenderer() = default;

bool WallOutlineRenderer::initialize() {
  if (initialized_)
    return true;

  shader_ = ShaderLoader::load("color_overlay", shader_directory_);
  if (!shader_) {
    spdlog::error("WallOutlineRenderer: Failed to load color_overlay shader");
    return false;
  }

  // Create quad VAO/VBO
  quad_vao_.create();
  quad_vbo_.create();

  glBindVertexArray(quad_vao_.get());
  glBindBuffer(GL_ARRAY_BUFFER, quad_vbo_.get());

  // Vertex format: x, y, r, g, b, a (6 floats per vertex)
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 6 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 6 * sizeof(float),
                        glByteOffset(2 * sizeof(float)));
  glEnableVertexAttribArray(1);

  glBindVertexArray(0);

  initialized_ = true;
  spdlog::debug("WallOutlineRenderer initialized");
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
  if (!tile)
    return false;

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
  // Two triangles forming a quad
  // Triangle 1: top-left, top-right, bottom-right
  quad_vertices_.insert(quad_vertices_.end(), {
                                                  x,
                                                  y,
                                                  r,
                                                  g,
                                                  b,
                                                  a,
                                                  x + w,
                                                  y,
                                                  r,
                                                  g,
                                                  b,
                                                  a,
                                                  x + w,
                                                  y + h,
                                                  r,
                                                  g,
                                                  b,
                                                  a,
                                              });
  // Triangle 2: top-left, bottom-right, bottom-left
  quad_vertices_.insert(quad_vertices_.end(), {
                                                  x,
                                                  y,
                                                  r,
                                                  g,
                                                  b,
                                                  a,
                                                  x + w,
                                                  y + h,
                                                  r,
                                                  g,
                                                  b,
                                                  a,
                                                  x,
                                                  y + h,
                                                  r,
                                                  g,
                                                  b,
                                                  a,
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

  if (!client_data_)
    return;

  // Reserve some space
  quad_vertices_.reserve(Config::Performance::WALL_VERTICES_RESERVE);

  // Chunk-based iteration skips empty regions and avoids O(W*H) tile lookups
  std::vector<Domain::Chunk *> visible_chunks;
  map.getVisibleChunks(start_x, start_y, end_x - 1, end_y - 1,
                       static_cast<int16_t>(floor_z), visible_chunks);

  auto checkWall = [&](const Domain::Tile *tile) -> bool {
    if (!tile)
      return false;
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
        if (!checkWall(tile))
          continue;

        const int x = chunk->world_x + lx;
        const int y = chunk->world_y + ly;
        const float center_x = x * TILE_SIZE - floor_offset + TILE_SIZE * 0.5f;
        const float center_y = y * TILE_SIZE - floor_offset + TILE_SIZE * 0.5f;

        // East neighbor (fast intra-chunk lookup when lx + 1 < 32)
        const bool east_wall =
            (lx + 1 < Domain::Chunk::SIZE)
                ? checkWall(chunk->getTileUnsafe(lx + 1, ly))
                : tileHasWall(map, x + 1, y, floor_z);
        if (east_wall) {
          addLineQuad(center_x, center_y, center_x + TILE_SIZE, center_y,
                      Config::Rendering::WALL_OUTLINE_WIDTH, YELLOW_R, YELLOW_G,
                      YELLOW_B, YELLOW_A);
        }

        // South neighbor (fast intra-chunk lookup when ly + 1 < 32)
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

void WallOutlineRenderer::render(const RenderContext &context) {
  // Check generic wall outline toggle
  if (!context.view_settings || !context.view_settings->show_wall_outline) {
    return;
  }

  // Only render on the current floor
  float floor_offset = FloorIterator::getFloorOffset(context.current_floor,
                                                     context.current_floor);

  const auto &map = context.map;
  const auto start_x = context.visible_bounds.start_x;
  const auto start_y = context.visible_bounds.start_y;
  const auto end_x = context.visible_bounds.end_x;
  const auto end_y = context.visible_bounds.end_y;
  const auto floor_z = context.current_floor;
  const auto &mvp = context.mvp_matrix;

  if (!initialized_)
    return;

  // Check cache
  bool cache_valid = (map.getRevision() == last_revision_) &&
                     (floor_z == last_floor_) && (start_x == last_start_x_) &&
                     (start_y == last_start_y_) && (end_x == last_end_x_) &&
                     (end_y == last_end_y_) &&
                     (floor_offset == last_floor_offset_);

  if (!cache_valid) {
    // Collect overlay data
    collectData(map, start_x, start_y, end_x, end_y, floor_z, floor_offset);

    // Update cache state
    last_revision_ = map.getRevision();
    last_floor_ = floor_z;
    last_start_x_ = start_x;
    last_start_y_ = start_y;
    last_end_x_ = end_x;
    last_end_y_ = end_y;
    last_floor_offset_ = floor_offset;

    // Upload to VBO (GL_STATIC_DRAW since we cache it until change)
    if (!quad_vertices_.empty()) {
      glBindVertexArray(quad_vao_.get());
      glBindBuffer(GL_ARRAY_BUFFER, quad_vbo_.get());
      glBufferData(GL_ARRAY_BUFFER, quad_vertices_.size() * sizeof(float),
                   quad_vertices_.data(), GL_STATIC_DRAW);
    }
  }

  // Early exit if nothing to draw
  if (quad_vertices_.empty())
    return;

  // Setup blending
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  shader_->use();
  shader_->setMat4("uMVP", mvp);

  // Draw quads (orange overlays and extruded yellow wall connections)
  glBindVertexArray(quad_vao_.get());
  glDrawArrays(GL_TRIANGLES, 0,
               static_cast<GLsizei>(quad_vertices_.size() / 6));

  glBindVertexArray(0);
}

} // namespace Rendering
} // namespace MapEditor
