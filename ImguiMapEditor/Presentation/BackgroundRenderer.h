#pragma once
#include "Rendering/Core/Texture.h"
#include "Services/StoragePaths.h"

namespace MapEditor::Rendering {
class GpuDevice;
}

namespace MapEditor::Presentation {

/**
 * Renders a background image for startup screens.
 *
 * Loads bundled data/background.jpg on first use and stretches it to fill the
 * viewport. Gracefully handles missing files.
 */
class BackgroundRenderer {
public:
  BackgroundRenderer() = default;
  ~BackgroundRenderer() = default;

  // Non-copyable
  BackgroundRenderer(const BackgroundRenderer &) = delete;
  BackgroundRenderer &operator=(const BackgroundRenderer &) = delete;

  /**
   * Attempt to load the bundled background.jpg image via StoragePaths.
   * Safe to call multiple times - only loads once once a valid device is
   * provided.
   * @return true if image was loaded, false if missing or failed
   */
  bool tryLoad(
      Rendering::GpuDevice *device = nullptr,
      const Services::StoragePaths &storage_paths = Services::StoragePaths{});

  /**
   * Render the tiled background to fill the viewport.
   * Uses ImGui background draw list to render behind all windows.
   * No-op if image not loaded.
   */
  void render();

  /**
   * Release GPU texture and reset load state.
   */
  void shutdown() noexcept;

  /**
   * Check if background image is loaded and ready.
   */
  [[nodiscard]] bool isLoaded() const { return texture_.isValid(); }

private:
  Rendering::Texture texture_;
  bool load_attempted_ = false;
};

} // namespace MapEditor::Presentation
