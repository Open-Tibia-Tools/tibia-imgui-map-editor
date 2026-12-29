#include "Presentation/BackgroundRenderer.h"

#include "Rendering/Core/GpuDevice.h"
#include "Services/StoragePaths.h"
#include "UI/Utils/ImGuiTexture.h"
#include "Utils/ImageFileLoader.h"
#include "Utils/PathUtf8.h"
#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <spdlog/spdlog.h>

namespace MapEditor::Presentation {

bool BackgroundRenderer::tryLoad(Rendering::GpuDevice *device,
                                 const Services::StoragePaths &storage_paths) {
  if (load_attempted_) {
    return texture_.isValid();
  }
  if (!device || !device->isValid()) {
    return false;
  }
  load_attempted_ = true;

  // Resolve bundled background.jpg via StoragePaths so launching from an
  // arbitrary working directory still finds the asset.
  const std::filesystem::path bg_path =
      storage_paths.findBundledFile("background.jpg");
  if (bg_path.empty()) {
    spdlog::debug("Background image not found: data/background.jpg");
    return false;
  }

  const auto loaded = Utils::loadRgbaImageFromFile(bg_path);
  if (!loaded.ok()) {
    spdlog::warn("Failed to load background image '{}': {}",
                 Utils::fromUtf8Path(bg_path), loaded.error);
    return false;
  }

  // Create texture from loaded data
  texture_ = Rendering::Texture(*device, static_cast<uint32_t>(loaded.image.width),
                                static_cast<uint32_t>(loaded.image.height),
                                loaded.image.data());

  spdlog::info("Loaded background image: {}x{}", loaded.image.width,
               loaded.image.height);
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
  const ImTextureID tex_id = UI::toImTextureId(texture_.textureHandle());
  ImVec2 p_min(0.0f, 0.0f);
  ImVec2 p_max(viewport_size.x, viewport_size.y);
  draw_list->AddImage(tex_id, p_min, p_max);
}

void BackgroundRenderer::shutdown() noexcept {
  texture_.reset();
  load_attempted_ = false;
}

} // namespace MapEditor::Presentation
