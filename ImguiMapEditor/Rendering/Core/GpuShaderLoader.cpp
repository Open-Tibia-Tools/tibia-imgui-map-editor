#include "Rendering/Core/GpuShaderLoader.h"

#include "Services/StoragePaths.h"
#include "Utils/PathUtf8.h"
#include <SDL3/SDL_error.h>
#include <cstdint>
#include <fstream>
#include <spdlog/spdlog.h>
#include <system_error>
#include <vector>

namespace MapEditor::Rendering {

namespace {

[[nodiscard]] bool isValidCompiledRoot(const std::filesystem::path &dir) {
  if (dir.empty()) {
    return false;
  }
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec) || ec) {
    return false;
  }
  for (std::string_view sub : {"dxil", "spv", "msl"}) {
    ec.clear();
    const auto candidate =
        dir / sub /
        std::string("color_overlay.vert.").append(sub);
    if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] std::filesystem::path safeCurrentPath() {
  std::error_code ec;
  auto cwd = std::filesystem::current_path(ec);
  return ec ? std::filesystem::path{} : cwd;
}

struct FormatInfo {
  SDL_GPUShaderFormat format = SDL_GPU_SHADERFORMAT_INVALID;
  std::string_view subdir;
  std::string_view ext;
  bool use_msl_entrypoint = false;
};

[[nodiscard]] FormatInfo getFormatInfo(SDL_GPUShaderFormat fmt) noexcept {
  switch (fmt) {
  case SDL_GPU_SHADERFORMAT_DXIL:
    return {SDL_GPU_SHADERFORMAT_DXIL, "dxil", ".dxil", false};
  case SDL_GPU_SHADERFORMAT_SPIRV:
    return {SDL_GPU_SHADERFORMAT_SPIRV, "spv", ".spv", false};
  case SDL_GPU_SHADERFORMAT_MSL:
    return {SDL_GPU_SHADERFORMAT_MSL, "msl", ".msl", true};
  default:
    return {};
  }
}

[[nodiscard]] bool readBinaryFile(const std::filesystem::path &path,
                                  std::vector<uint8_t> &out_bytes) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file) {
    return false;
  }
  const std::streamsize size = file.tellg();
  if (size <= 0) {
    return false;
  }
  out_bytes.resize(static_cast<size_t>(size));
  file.seekg(0, std::ios::beg);
  return static_cast<bool>(
      file.read(reinterpret_cast<char *>(out_bytes.data()), size));
}

} // namespace

std::filesystem::path GpuShaderLoader::resolveCompiledShadersRoot(
    const std::filesystem::path &shader_directory) {
  std::vector<std::filesystem::path> candidates;

  if (!shader_directory.empty()) {
    candidates.push_back(shader_directory / "compiled");
    candidates.push_back(shader_directory);
  }

  if (const auto bundled = Services::StoragePaths::findBundledShadersDir();
      !bundled.empty()) {
    candidates.push_back(bundled / "compiled");
    candidates.push_back(bundled);
  }

  const auto exe_dir = Services::StoragePaths::getExecutableDir();
  if (!exe_dir.empty()) {
    candidates.push_back(exe_dir / "data" / "shaders" / "compiled");
    candidates.push_back(exe_dir / "shaders" / "compiled");
    candidates.push_back(exe_dir / ".." / "ImguiMapEditor" / "shaders" /
                         "compiled");
    candidates.push_back(exe_dir / ".." / ".." / "ImguiMapEditor" / "shaders" /
                         "compiled");
    candidates.push_back(exe_dir / ".." / ".." / ".." / "ImguiMapEditor" /
                         "shaders" / "compiled");
  }

  const auto cwd = safeCurrentPath();
  if (!cwd.empty()) {
    candidates.push_back(cwd / "data" / "shaders" / "compiled");
    candidates.push_back(cwd / "shaders" / "compiled");
    candidates.push_back(cwd / "ImguiMapEditor" / "shaders" / "compiled");
    candidates.push_back(cwd / ".." / "ImguiMapEditor" / "shaders" /
                         "compiled");
  }

  for (const auto &candidate : candidates) {
    if (isValidCompiledRoot(candidate)) {
      return candidate.lexically_normal();
    }
  }
  return {};
}

SDL_GPUShaderFormat
GpuShaderLoader::selectPreferredFormat(SDL_GPUDevice *device) noexcept {
  if (device == nullptr) {
    return SDL_GPU_SHADERFORMAT_INVALID;
  }

  const SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(device);
  const char *raw_driver = SDL_GetGPUDeviceDriver(device);
  const std::string_view driver =
      raw_driver != nullptr ? std::string_view(raw_driver) : std::string_view{};

  if (driver == "direct3d12" && (supported & SDL_GPU_SHADERFORMAT_DXIL) != 0) {
    return SDL_GPU_SHADERFORMAT_DXIL;
  }
  if (driver == "vulkan" && (supported & SDL_GPU_SHADERFORMAT_SPIRV) != 0) {
    return SDL_GPU_SHADERFORMAT_SPIRV;
  }
  if (driver == "metal" && (supported & SDL_GPU_SHADERFORMAT_MSL) != 0) {
    return SDL_GPU_SHADERFORMAT_MSL;
  }

  if ((supported & SDL_GPU_SHADERFORMAT_DXIL) != 0) {
    return SDL_GPU_SHADERFORMAT_DXIL;
  }
  if ((supported & SDL_GPU_SHADERFORMAT_SPIRV) != 0) {
    return SDL_GPU_SHADERFORMAT_SPIRV;
  }
  if ((supported & SDL_GPU_SHADERFORMAT_MSL) != 0) {
    return SDL_GPU_SHADERFORMAT_MSL;
  }

  return SDL_GPU_SHADERFORMAT_INVALID;
}

GpuShader
GpuShaderLoader::loadStage(SDL_GPUDevice *device,
                           const ShaderStageMeta &stage_meta,
                           SDL_GPUShaderStage stage,
                           const std::filesystem::path &shader_directory) {
  if (device == nullptr || stage_meta.name.empty()) {
    return {};
  }

  const SDL_GPUShaderFormat format = selectPreferredFormat(device);
  const FormatInfo fmt_info = getFormatInfo(format);
  if (fmt_info.format == SDL_GPU_SHADERFORMAT_INVALID) {
    spdlog::error("GpuShaderLoader: no supported shader format for device");
    return {};
  }

  const std::filesystem::path root =
      resolveCompiledShadersRoot(shader_directory);
  if (root.empty()) {
    spdlog::error("GpuShaderLoader: could not locate compiled shaders root");
    return {};
  }

  std::string filename(stage_meta.name);
  filename.append(fmt_info.ext);
  const std::filesystem::path shader_path = root / fmt_info.subdir / filename;

  std::vector<uint8_t> bytecode;
  if (!readBinaryFile(shader_path, bytecode)) {
    spdlog::error("GpuShaderLoader: failed to read '{}'",
                  Utils::fromUtf8Path(shader_path));
    return {};
  }

  const std::string entrypoint(fmt_info.use_msl_entrypoint
                                   ? stage_meta.msl_entry_point
                                   : stage_meta.entry_point);

  SDL_GPUShaderCreateInfo info{};
  info.code_size = bytecode.size();
  info.code = bytecode.data();
  info.entrypoint = entrypoint.c_str();
  info.format = fmt_info.format;
  info.stage = stage;
  info.num_samplers = stage_meta.num_samplers;
  info.num_storage_textures = stage_meta.num_storage_textures;
  info.num_storage_buffers = stage_meta.num_storage_buffers;
  info.num_uniform_buffers = stage_meta.num_uniform_buffers;

  GpuShader shader(device, SDL_CreateGPUShader(device, &info));
  if (!shader) {
    spdlog::error("GpuShaderLoader: SDL_CreateGPUShader failed for '{}': {}",
                  Utils::fromUtf8Path(shader_path), SDL_GetError());
    return {};
  }
  return shader;
}

LoadedShaderProgram
GpuShaderLoader::loadProgram(SDL_GPUDevice *device, ShaderId shader_id,
                             const std::filesystem::path &shader_directory) {
  const ShaderProgramMeta &meta = getShaderMetadata(shader_id);
  LoadedShaderProgram prog;
  prog.vertex = loadStage(device, meta.vertex, SDL_GPU_SHADERSTAGE_VERTEX,
                          shader_directory);
  if (!prog.vertex) {
    return {};
  }
  prog.fragment = loadStage(device, meta.fragment, SDL_GPU_SHADERSTAGE_FRAGMENT,
                            shader_directory);
  if (!prog.fragment) {
    prog.vertex.reset();
    return {};
  }
  return prog;
}

LoadedShaderProgram
GpuShaderLoader::loadProgram(SDL_GPUDevice *device,
                             std::string_view shader_name,
                             const std::filesystem::path &shader_directory) {
  const ShaderProgramMeta *meta = findShaderMetadata(shader_name);
  if (meta == nullptr) {
    spdlog::error("GpuShaderLoader: unknown shader '{}'", shader_name);
    return {};
  }
  return loadProgram(device, meta->id, shader_directory);
}

GpuComputePipeline GpuShaderLoader::loadComputePipeline(
    SDL_GPUDevice *device, ComputeShaderId shader_id,
    const std::filesystem::path &shader_directory) {
  if (device == nullptr || shader_id >= ComputeShaderId::Count) {
    return {};
  }

  const ComputeShaderMeta &meta = getComputeShaderMetadata(shader_id);
  const SDL_GPUShaderFormat format = selectPreferredFormat(device);
  const FormatInfo fmt_info = getFormatInfo(format);
  if (fmt_info.format == SDL_GPU_SHADERFORMAT_INVALID) {
    spdlog::error("GpuShaderLoader: no supported compute shader format");
    return {};
  }

  const std::filesystem::path root =
      resolveCompiledShadersRoot(shader_directory);
  if (root.empty()) {
    spdlog::error("GpuShaderLoader: could not locate compiled shaders root");
    return {};
  }

  std::string filename(meta.name);
  filename.append(fmt_info.ext);
  const std::filesystem::path shader_path = root / fmt_info.subdir / filename;

  std::vector<uint8_t> bytecode;
  if (!readBinaryFile(shader_path, bytecode)) {
    spdlog::error("GpuShaderLoader: failed to read compute shader '{}'",
                  Utils::fromUtf8Path(shader_path));
    return {};
  }

  const std::string entrypoint(fmt_info.use_msl_entrypoint
                                   ? meta.msl_entry_point
                                   : meta.entry_point);

  SDL_GPUComputePipelineCreateInfo info{};
  info.code_size = bytecode.size();
  info.code = bytecode.data();
  info.entrypoint = entrypoint.c_str();
  info.format = fmt_info.format;
  info.num_samplers = meta.num_samplers;
  info.num_readonly_storage_textures = meta.num_readonly_storage_textures;
  info.num_readonly_storage_buffers = meta.num_readonly_storage_buffers;
  info.num_readwrite_storage_textures = meta.num_readwrite_storage_textures;
  info.num_readwrite_storage_buffers = meta.num_readwrite_storage_buffers;
  info.num_uniform_buffers = meta.num_uniform_buffers;
  info.threadcount_x = meta.threadcount_x;
  info.threadcount_y = meta.threadcount_y;
  info.threadcount_z = meta.threadcount_z;

  GpuComputePipeline pipeline(device,
                              SDL_CreateGPUComputePipeline(device, &info));
  if (!pipeline) {
    spdlog::error("GpuShaderLoader: SDL_CreateGPUComputePipeline failed for "
                  "'{}': {}",
                  Utils::fromUtf8Path(shader_path), SDL_GetError());
  }
  return pipeline;
}

} // namespace MapEditor::Rendering
