#pragma once

#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/GpuShaderLoader.h"
#include "Rendering/Resources/ShaderMetadata.h"
#include <SDL3/SDL_gpu.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <unordered_map>

namespace MapEditor::Rendering {

enum class PipelineId : uint8_t {
  ColorOverlay = 0,
  LightOverlayMultiply,
  Minimap,
  SilhouetteOverlay,
  SpriteBatchPreserveDest,
  SpriteBatchAccumulate,
  TileBatchPreserveDest,
  TileBatchAccumulate,
  TileBatchOpaque,
  FloorFade,
  Count
};

class GpuPipelineCache {
public:
  GpuPipelineCache() noexcept = default;
  ~GpuPipelineCache();

  GpuPipelineCache(const GpuPipelineCache &) = delete;
  GpuPipelineCache &operator=(const GpuPipelineCache &) = delete;
  GpuPipelineCache(GpuPipelineCache &&) noexcept = default;
  GpuPipelineCache &operator=(GpuPipelineCache &&) noexcept = default;

  bool initialize(SDL_GPUDevice *device,
                  std::filesystem::path shader_directory = {});
  void shutdown() noexcept;

  [[nodiscard]] SDL_GPUGraphicsPipeline *
  getOrCreate(PipelineId id, SDL_GPUTextureFormat color_format);

  [[nodiscard]] SDL_GPUComputePipeline *
  getOrCreateCompute(ComputeShaderId id);

  [[nodiscard]] bool prewarmAll(SDL_GPUTextureFormat color_format);

  [[nodiscard]] bool isInitialized() const noexcept {
    return device_ != nullptr;
  }
  [[nodiscard]] size_t cachedPipelineCount() const noexcept {
    return pipelines_.size();
  }

private:
  struct PipelineKey {
    PipelineId id = PipelineId::ColorOverlay;
    SDL_GPUTextureFormat color_format = SDL_GPU_TEXTUREFORMAT_INVALID;

    [[nodiscard]] bool operator==(const PipelineKey &other) const noexcept =
        default;
  };

  struct PipelineKeyHash {
    [[nodiscard]] size_t operator()(const PipelineKey &k) const noexcept {
      return (static_cast<size_t>(k.id) << 16) ^
             static_cast<size_t>(k.color_format);
    }
  };

  [[nodiscard]] const LoadedShaderProgram *getOrLoadShaders(ShaderId id);
  [[nodiscard]] GpuGraphicsPipeline
  createPipeline(PipelineId id, SDL_GPUTextureFormat color_format);

  SDL_GPUDevice *device_ = nullptr;
  std::filesystem::path shader_directory_;
  std::array<LoadedShaderProgram, static_cast<size_t>(ShaderId::Count)>
      shaders_{};
  std::array<GpuComputePipeline, static_cast<size_t>(ComputeShaderId::Count)>
      compute_pipelines_{};
  std::unordered_map<PipelineKey, GpuGraphicsPipeline, PipelineKeyHash>
      pipelines_;
};

} // namespace MapEditor::Rendering
