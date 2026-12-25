#include "Utils/ImageFileLoader.h"

#include <fstream>
#include <limits>
#include <utility>
#include <vector>

#ifndef STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_IMPLEMENTATION
#endif
#include <stb_image.h>

namespace MapEditor::Utils {

void RgbaImageDeleter::operator()(unsigned char *ptr) const noexcept {
  if (ptr) {
    stbi_image_free(ptr);
  }
}

ImageLoadResult loadRgbaImageFromFile(const std::filesystem::path &path) {
  ImageLoadResult result;
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file.is_open()) {
    result.error = "unable to open file";
    return result;
  }

  const std::streampos end_pos = file.tellg();
  if (end_pos <= 0 ||
      end_pos > static_cast<std::streampos>(std::numeric_limits<int>::max())) {
    result.error = "invalid file size";
    return result;
  }

  std::vector<stbi_uc> bytes(static_cast<size_t>(end_pos));
  file.seekg(0, std::ios::beg);
  if (!file.read(reinterpret_cast<char *>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()))) {
    result.error = "failed reading file bytes";
    return result;
  }

  int width = 0;
  int height = 0;
  int channels = 0;
  std::unique_ptr<unsigned char, RgbaImageDeleter> decoded(
      stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()),
                            &width, &height, &channels, 4));
  if (!decoded || width <= 0 || height <= 0) {
    const char *reason = stbi_failure_reason();
    result.error = reason ? reason : "unknown image decode error";
    return result;
  }

  result.image.pixels = std::move(decoded);
  result.image.width = width;
  result.image.height = height;
  result.image.source_channels = channels;
  return result;
}

} // namespace MapEditor::Utils
