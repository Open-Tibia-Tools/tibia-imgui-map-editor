#pragma once

#include <filesystem>
#include <memory>
#include <string>

namespace MapEditor::Utils {

struct RgbaImageDeleter {
  void operator()(unsigned char *ptr) const noexcept;
};

struct LoadedRgbaImage {
  std::unique_ptr<unsigned char, RgbaImageDeleter> pixels;
  int width = 0;
  int height = 0;
  int source_channels = 0;

  [[nodiscard]] bool isValid() const noexcept {
    return pixels != nullptr && width > 0 && height > 0;
  }

  [[nodiscard]] unsigned char *data() noexcept { return pixels.get(); }
  [[nodiscard]] const unsigned char *data() const noexcept {
    return pixels.get();
  }
};

struct ImageLoadResult {
  LoadedRgbaImage image;
  std::string error;

  [[nodiscard]] bool ok() const noexcept { return image.isValid(); }
};

/**
 * Load an image file from a UTF-8/native std::filesystem::path and decode it to
 * tightly-packed 4-channel RGBA bytes (8 bits/channel).
 *
 * Reads bytes via std::ifstream(path) before decoding in memory so non-ASCII
 * Windows paths work reliably without narrow-char fopen() issues.
 */
[[nodiscard]] ImageLoadResult
loadRgbaImageFromFile(const std::filesystem::path &path);

} // namespace MapEditor::Utils
