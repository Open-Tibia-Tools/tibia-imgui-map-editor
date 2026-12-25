#include "Rendering/Resources/ShaderLoader.h"
#include "Utils/PathUtf8.h"
#include <fstream>
#include <mutex>
#include <spdlog/spdlog.h>
#include <sstream>
#include <system_error>

namespace MapEditor::Rendering {

namespace {

struct DefaultShaderDirState {
  std::mutex mutex;
  std::filesystem::path directory{"data/shaders"};
};

DefaultShaderDirState &defaultShaderDirState() {
  static DefaultShaderDirState state;
  return state;
}

} // namespace

std::optional<ShaderPaths> ShaderLoader::resolveShaderPaths(
    std::string_view shader_name,
    const std::filesystem::path &shader_directory) {
  if (shader_name.empty() || shader_directory.empty()) {
    return std::nullopt;
  }

  std::string vert_name;
  vert_name.reserve(shader_name.size() + 5u);
  vert_name.append(shader_name);
  vert_name.append(".vert");

  std::string frag_name;
  frag_name.reserve(shader_name.size() + 5u);
  frag_name.append(shader_name);
  frag_name.append(".frag");

  const std::filesystem::path vertex_path = shader_directory / vert_name;
  const std::filesystem::path fragment_path = shader_directory / frag_name;

  std::error_code ec;
  const bool has_vert =
      std::filesystem::is_regular_file(vertex_path, ec) && !ec;
  ec.clear();
  const bool has_frag =
      std::filesystem::is_regular_file(fragment_path, ec) && !ec;
  if (!has_vert || !has_frag) {
    return std::nullopt;
  }

  return ShaderPaths{vertex_path.lexically_normal(),
                     fragment_path.lexically_normal()};
}

std::optional<ShaderPaths>
ShaderLoader::resolveShaderPaths(std::string_view shader_name) {
  return resolveShaderPaths(shader_name, getShaderDirectory());
}

std::unique_ptr<Shader>
ShaderLoader::loadFromFiles(const std::filesystem::path &vertex_path,
                            const std::filesystem::path &fragment_path) {
  std::string vertex_source = readFile(vertex_path);
  if (vertex_source.empty()) {
    spdlog::error("Failed to read vertex shader: {}",
                  Utils::fromUtf8Path(vertex_path));
    return nullptr;
  }

  std::string fragment_source = readFile(fragment_path);
  if (fragment_source.empty()) {
    spdlog::error("Failed to read fragment shader: {}",
                  Utils::fromUtf8Path(fragment_path));
    return nullptr;
  }

  auto shader = std::make_unique<Shader>(vertex_source, fragment_source);
  if (!shader->isValid()) {
    spdlog::error("Failed to compile shader from {} and {}: {}",
                  Utils::fromUtf8Path(vertex_path),
                  Utils::fromUtf8Path(fragment_path),
                  shader->getError());
    return nullptr;
  }

  spdlog::info("Loaded shader: {} + {}",
               Utils::fromUtf8Path(vertex_path.filename()),
               Utils::fromUtf8Path(fragment_path.filename()));
  return shader;
}

std::filesystem::path ShaderLoader::resolveEffectiveDirectory(
    const std::filesystem::path &shader_directory) {
  return shader_directory.empty() ? getShaderDirectory() : shader_directory;
}

std::unique_ptr<Shader>
ShaderLoader::load(std::string_view shader_name,
                   const std::filesystem::path &shader_directory) {
  const auto effective_dir = resolveEffectiveDirectory(shader_directory);
  const auto paths = resolveShaderPaths(shader_name, effective_dir);
  if (!paths) {
    spdlog::error("Shader '{}' (.vert/.frag) not found in '{}'", shader_name,
                  Utils::fromUtf8Path(effective_dir));
    return nullptr;
  }
  return loadFromFiles(paths->vertex, paths->fragment);
}

// Retained strictly for TooltipBubbleRenderer and default-constructed GL tests;
// all other renderers inject an explicit shader_directory into load(name, dir).
std::unique_ptr<Shader> ShaderLoader::load(std::string_view shader_name) {
  return load(shader_name, getShaderDirectory());
}

std::string ShaderLoader::readFile(const std::filesystem::path &path) {
  std::ifstream file(path, std::ios::in | std::ios::binary);
  if (!file) {
    spdlog::error("Cannot open file: {}", Utils::fromUtf8Path(path));
    return "";
  }

  std::ostringstream contents;
  contents << file.rdbuf();
  return contents.str();
}

void ShaderLoader::setShaderDirectory(std::filesystem::path path) {
  auto &state = defaultShaderDirState();
  const std::filesystem::path normalized = path.lexically_normal();
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    state.directory = normalized;
  }
  spdlog::info("Shader directory set to: {}", Utils::fromUtf8Path(normalized));
}

std::filesystem::path ShaderLoader::getShaderDirectory() {
  auto &state = defaultShaderDirState();
  std::lock_guard<std::mutex> lock(state.mutex);
  return state.directory;
}

} // namespace MapEditor::Rendering
