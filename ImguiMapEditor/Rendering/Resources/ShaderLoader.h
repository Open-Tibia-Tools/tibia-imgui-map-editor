#pragma once
#include "Rendering/Core/Shader.h"
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace MapEditor::Rendering {

struct ShaderPaths {
  std::filesystem::path vertex;
  std::filesystem::path fragment;
};

/**
 * Utility for loading GLSL shaders from external files.
 *
 * Prefer passing an explicit shader directory via the 2-arg static overloads
 * (`resolveShaderPaths(name, dir)` / `load(name, dir)`) over relying on the
 * startup-configured default shader directory.
 */
class ShaderLoader {
public:
  /**
   * Resolve vertex and fragment paths in an explicit directory, returning
   * std::nullopt unless BOTH .vert and .frag exist as regular files.
   */
  [[nodiscard]] static std::optional<ShaderPaths>
  resolveShaderPaths(std::string_view shader_name,
                     const std::filesystem::path &shader_directory);

  /**
   * Resolve vertex and fragment paths using the configured default shader
   * directory, returning std::nullopt unless BOTH .vert and .frag exist.
   */
  [[nodiscard]] static std::optional<ShaderPaths>
  resolveShaderPaths(std::string_view shader_name);

  /**
   * Load a shader from explicit vertex and fragment files.
   * @param vertex_path Path to .vert file
   * @param fragment_path Path to .frag file
   * @return Shader if successful, nullptr on error
   */
  [[nodiscard]] static std::unique_ptr<Shader>
  loadFromFiles(const std::filesystem::path &vertex_path,
                const std::filesystem::path &fragment_path);

  /**
   * Load a shader by base name from an explicit shader directory.
   * When `shader_directory` is empty, falls back to the configured default
   * shader directory (for standalone tests and unmodified legacy callers).
   * @param shader_name Base name without extension (e.g., "sprite_batch")
   * @param shader_directory Directory containing shader files (or empty for default)
   * @return Shader if successful, nullptr on error
   */
  [[nodiscard]] static std::unique_ptr<Shader>
  load(std::string_view shader_name,
       const std::filesystem::path &shader_directory);

  /**
   * Return `shader_directory` when non-empty, or the configured default shader
   * directory otherwise.
   */
  [[nodiscard]] static std::filesystem::path
  resolveEffectiveDirectory(const std::filesystem::path &shader_directory);

  /**
   * Load a shader by base name using the configured default shader directory.
   * Retained strictly for legacy/unmodified callers such as
   * TooltipBubbleRenderer and default-constructed standalone GL tests; all
   * other renderers inject an explicit shader directory via load(name, dir).
   * @param shader_name Base name without extension (e.g., "sprite_batch")
   * @return Shader if successful, nullptr on error
   */
  [[nodiscard]] static std::unique_ptr<Shader>
  load(std::string_view shader_name);

  /**
   * Read entire file contents as string.
   * @param path Path to file
   * @return File contents, empty string on error
   */
  [[nodiscard]] static std::string readFile(const std::filesystem::path &path);

  /**
   * Configure the default shader directory for 1-arg static overloads.
   * Called at startup by Application (and by GL tests).
   */
  static void setShaderDirectory(std::filesystem::path path);

  /**
   * Get the currently configured default shader directory.
   */
  [[nodiscard]] static std::filesystem::path getShaderDirectory();
};

} // namespace MapEditor::Rendering
