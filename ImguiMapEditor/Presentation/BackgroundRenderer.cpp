#include "Presentation/BackgroundRenderer.h"
// Note: stb_image may already be implemented elsewhere in the project.
// If there are linker errors about duplicate symbols, remove this
// implementation block.
#ifndef STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_IMPLEMENTATION
#endif
#include <stb_image.h>

#include "Utils/PathUtf8.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <limits>
#include <spdlog/spdlog.h>
#include <system_error>
#include <vector>

namespace MapEditor::Presentation {

bool BackgroundRenderer::tryLoad() {
  if (load_attempted_) {
    return texture_.isValid();
  }
  load_attempted_ = true;

  // Look for background.jpg in data/ folder next to executable
  std::error_code ec;
  const std::filesystem::path exe_path = std::filesystem::current_path(ec);
  if (ec) {
    return false;
  }
  const std::filesystem::path bg_path = exe_path / "data" / "background.jpg";

  if (!std::filesystem::exists(bg_path, ec) || ec) {
    spdlog::debug("Background image not found: {}",
                  Utils::fromUtf8Path(bg_path));
    return false;
  }

  std::ifstream file(bg_path, std::ios::binary | std::ios::ate);
  if (!file.is_open()) {
    spdlog::warn("Failed to open background image: {}",
                 Utils::fromUtf8Path(bg_path));
    return false;
  }
  const std::streampos end_pos = file.tellg();
  if (end_pos <= 0 ||
      end_pos > static_cast<std::streampos>(std::numeric_limits<int>::max())) {
    spdlog::warn("Invalid background image size: {}",
                 Utils::fromUtf8Path(bg_path));
    return false;
  }
  std::vector<stbi_uc> bytes(static_cast<size_t>(end_pos));
  file.seekg(0, std::ios::beg);
  if (!file.read(reinterpret_cast<char *>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()))) {
    spdlog::warn("Failed to read background image: {}",
                 Utils::fromUtf8Path(bg_path));
    return false;
  }

  // Load image from memory so non-ASCII Windows paths work reliably
  int width = 0;
  int height = 0;
  int channels = 0;
  unsigned char *data = stbi_load_from_memory(
      bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels,
      4);

  if (!data) {
    spdlog::warn("Failed to load background image: {}", stbi_failure_reason());
    return false;
  }

  // Create texture from loaded data
  texture_ = Rendering::Texture(static_cast<uint32_t>(width),
                                static_cast<uint32_t>(height), data);

  stbi_image_free(data);

  spdlog::info("Loaded background image: {}x{}", width, height);
  return texture_.isValid();
}

void BackgroundRenderer::render() {
  if (!isLoaded()) {
    return;
  }

  // Get viewport size
  ImGuiIO &io = ImGui::GetIO();
  ImVec2 viewport_size = io.DisplaySize;

  // Get background draw list (renders behind everything)
  ImDrawList *draw_list = ImGui::GetBackgroundDrawList();

  // Stretch image to fill entire viewport
  const ImTextureID tex_id =
      static_cast<ImTextureID>(static_cast<uintptr_t>(texture_.id()));
  ImVec2 p_min(0.0f, 0.0f);
  ImVec2 p_max(viewport_size.x, viewport_size.y);
  draw_list->AddImage(tex_id, p_min, p_max);
}

} // namespace MapEditor::Presentation
