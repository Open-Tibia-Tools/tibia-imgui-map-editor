#pragma once

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ItemType.h"
#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/IRenderPass.h"
#include <SDL3/SDL_gpu.h>
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <vector>

namespace MapEditor {

namespace Services {
class ClientDataService;
}

namespace Rendering {

class GpuDevice;
class GpuPipelineCache;
class GpuStagingRing;

/**
 * Renders wall outline overlays on the map viewport via PipelineId::ColorOverlay.
 *
 * Two types of overlays:
 * 1. Orange semi-transparent boxes on "blocking ground" tiles
 *    (Unpassable + BlockMissiles + !Moveable + top_order==0)
 * 2. Yellow lines connecting adjacent "wall" tiles
 *    (Unpassable + BlockMissiles + !Moveable + top_order!=0)
 */
class WallOutlineRenderer : public IRenderPass {
public:
  explicit WallOutlineRenderer(Services::ClientDataService *client_data,
                               std::filesystem::path shader_directory = {});
  ~WallOutlineRenderer() override { shutdown(); }

  WallOutlineRenderer(const WallOutlineRenderer &) = delete;
  WallOutlineRenderer &operator=(const WallOutlineRenderer &) = delete;

  [[nodiscard]] bool initialize(GpuDevice &device, GpuPipelineCache &pipelines);
  void shutdown() noexcept;
  [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }

  void prepare(SDL_GPUCopyPass *copy_pass, GpuStagingRing &staging,
               const RenderContext &context);

  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format,
              const glm::mat4 &mvp) const;

  void record(SDL_GPURenderPass *render_pass,
              SDL_GPUTextureFormat target_format, const glm::mat4 &mvp,
              SDL_GPUCommandBuffer *cmd = nullptr) const;

  void render(const RenderContext & /*context*/) override {}

private:
  static constexpr float TILE_SIZE = Config::Rendering::TILE_SIZE;

  static constexpr float ORANGE_R = Config::Rendering::WALL_HOOK_COLOR_R;
  static constexpr float ORANGE_G = Config::Rendering::WALL_HOOK_COLOR_G;
  static constexpr float ORANGE_B = Config::Rendering::WALL_HOOK_COLOR_B;
  static constexpr float ORANGE_A = Config::Rendering::WALL_HOOK_COLOR_A;

  static constexpr float YELLOW_R = Config::Rendering::WALL_CONN_COLOR_R;
  static constexpr float YELLOW_G = Config::Rendering::WALL_CONN_COLOR_G;
  static constexpr float YELLOW_B = Config::Rendering::WALL_CONN_COLOR_B;
  static constexpr float YELLOW_A = Config::Rendering::WALL_CONN_COLOR_A;

  bool isBlockingGround(const Domain::ItemType &type) const;
  bool isWallItem(const Domain::ItemType &type) const;
  bool tileHasWall(const Domain::ChunkedMap &map, int x, int y, int z) const;

  void collectData(const Domain::ChunkedMap &map, int start_x, int start_y,
                   int end_x, int end_y, int floor_z, float floor_offset);

  void addQuad(float x, float y, float w, float h, float r, float g, float b,
               float a);

  void addLineQuad(float x1, float y1, float x2, float y2, float thickness,
                   float r, float g, float b, float a);

  [[nodiscard]] bool ensureBufferCapacity(uint32_t byte_size);

  Services::ClientDataService *client_data_ = nullptr;
  std::filesystem::path shader_directory_;

  GpuDevice *device_ = nullptr;
  GpuPipelineCache *pipelines_ = nullptr;
  GpuBuffer quad_vbo_;
  uint32_t gpu_capacity_bytes_ = 0;

  std::vector<float> quad_vertices_; // x, y, r, g, b, a per vertex
  uint32_t vertex_count_ = 0;
  bool visible_this_frame_ = false;
  bool initialized_ = false;

  uint32_t last_revision_ = 0;
  int last_floor_ = -128;
  int last_start_x_ = -1;
  int last_start_y_ = -1;
  int last_end_x_ = -1;
  int last_end_y_ = -1;
  float last_floor_offset_ = 0.0f;
};

} // namespace Rendering
} // namespace MapEditor
