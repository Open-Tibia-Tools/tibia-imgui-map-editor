#pragma once

#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Resources/ShaderMetadata.h"
#include "Services/StoragePaths.h"
#include <SDL3/SDL_gpu.h>
#include <filesystem>

namespace MapEditor::Rendering {

struct LoadedShaderProgram {
  GpuShader vertex;
  GpuShader fragment;

  [[nodiscard]] bool isValid() const noexcept {
    return vertex.isValid() && fragment.isValid();
  }
};

class GpuShaderLoader {
public:
  [[nodiscard]] static std::filesystem::path
  resolveCompiledShadersRoot(
      const std::filesystem::path &shader_directory = {},
      const Services::StoragePaths &storage_paths = Services::StoragePaths{});

  [[nodiscard]] static SDL_GPUShaderFormat
  selectPreferredFormat(SDL_GPUDevice *device) noexcept;

  [[nodiscard]] static GpuShader
  loadStage(SDL_GPUDevice *device, const ShaderStageMeta &stage_meta,
            SDL_GPUShaderStage stage,
            const std::filesystem::path &shader_directory = {},
            const Services::StoragePaths &storage_paths = Services::StoragePaths{});

  [[nodiscard]] static LoadedShaderProgram
  loadProgram(SDL_GPUDevice *device, ShaderId shader_id,
              const std::filesystem::path &shader_directory = {},
              const Services::StoragePaths &storage_paths = Services::StoragePaths{});

  [[nodiscard]] static GpuComputePipeline
  loadComputePipeline(
      SDL_GPUDevice *device, ComputeShaderId shader_id,
      const std::filesystem::path &shader_directory = {},
      const Services::StoragePaths &storage_paths = Services::StoragePaths{});
};

} // namespace MapEditor::Rendering
