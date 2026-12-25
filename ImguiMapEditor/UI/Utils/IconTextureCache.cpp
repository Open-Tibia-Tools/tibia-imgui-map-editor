#include "IconTextureCache.h"

#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <vector>
#include <spdlog/spdlog.h>
#include <stb_image.h>

#include "Rendering/Core/Texture.h"
#include "Services/StoragePaths.h"
#include "Utils/PathUtf8.h"

namespace MapEditor::UI {

namespace {

void makeBackgroundTransparent(unsigned char *data, int width, int height) {
  if (!data || width <= 0 || height <= 0) return;

  std::vector<bool> visited(width * height, false);
  std::vector<std::pair<int, int>> queue;
  queue.reserve(width * height);

  // Read target background color from top-left corner
  unsigned char bgR = data[0];
  unsigned char bgG = data[1];
  unsigned char bgB = data[2];

  auto isBackgroundPixel = [&](int x, int y) {
    int idx = (y * width + x) * 4;
    unsigned char r = data[idx + 0];
    unsigned char g = data[idx + 1];
    unsigned char b = data[idx + 2];
    unsigned char a = data[idx + 3];

    if (a == 0) return false; // Already transparent
    
    // Check if it matches the corner color (grey)
    if (r == bgR && g == bgG && b == bgB) return true;
    // Check if it matches pure white (255, 255, 255)
    if (r == 255 && g == 255 && b == 255) return true;
    // Check if it matches magenta (255, 0, 255)
    if (r == 255 && g == 0 && b == 255) return true;
    
    return false;
  };

  // Add the 4 corners as start points for flood fill
  std::vector<std::pair<int, int>> starts = {
      {0, 0}, {width - 1, 0}, {0, height - 1}, {width - 1, height - 1}};

  for (const auto &start : starts) {
    int sx = start.first;
    int sy = start.second;
    if (sx >= 0 && sx < width && sy >= 0 && sy < height) {
      if (isBackgroundPixel(sx, sy)) {
        int idx = sy * width + sx;
        if (!visited[idx]) {
          visited[idx] = true;
          queue.push_back({sx, sy});
        }
      }
    }
  }

  size_t head = 0;
  while (head < queue.size()) {
    auto [cx, cy] = queue[head++];

    // Make this pixel transparent
    int idx = (cy * width + cx) * 4;
    data[idx + 3] = 0;

    // Neighbors (4-connectivity)
    int dx[] = {-1, 1, 0, 0};
    int dy[] = {0, 0, -1, 1};

    for (int i = 0; i < 4; ++i) {
      int nx = cx + dx[i];
      int ny = cy + dy[i];
      if (nx >= 0 && nx < width && ny >= 0 && ny < height) {
        int nidx = ny * width + nx;
        if (!visited[nidx] && isBackgroundPixel(nx, ny)) {
          visited[nidx] = true;
          queue.push_back({nx, ny});
        }
      }
    }
  }
}

std::vector<std::filesystem::path> buildAssetDirCandidates(
    const std::filesystem::path &requestedDir) {
  std::vector<std::filesystem::path> candidates;
  const auto exeDir = Services::StoragePaths::getExecutableDir();
  std::error_code ec;
  const auto cwd = std::filesystem::current_path(ec);
  const auto safeCwd = ec ? std::filesystem::path{} : cwd;

  if (!exeDir.empty()) {
    candidates.push_back(exeDir / requestedDir);
  }
  candidates.push_back(requestedDir);
  if (!exeDir.empty()) {
    candidates.push_back(exeDir / ".." / requestedDir);
    candidates.push_back(exeDir / ".." / ".." / requestedDir);
  }
  if (!safeCwd.empty()) {
    candidates.push_back(safeCwd / "assets" / "png");
    candidates.push_back(safeCwd / ".." / "assets" / "png");
    candidates.push_back(safeCwd / ".." / ".." / "assets" / "png");
  }
  return candidates;
}

std::filesystem::path resolveAssetsDirectory(
    const std::filesystem::path &requestedDir,
    const std::vector<std::filesystem::path> &candidates) {
  std::error_code ec;
  if (requestedDir.is_absolute()) {
    if (std::filesystem::is_directory(requestedDir, ec) && !ec) {
      return requestedDir.lexically_normal();
    }
    return requestedDir;
  }

  for (const auto &candidate : candidates) {
    ec.clear();
    if (!candidate.empty() && std::filesystem::is_directory(candidate, ec) && !ec) {
      return candidate.lexically_normal();
    }
  }
  return requestedDir;
}

[[nodiscard]] unsigned char *loadRgbaFromPath(const std::filesystem::path &path,
                                              int &width, int &height,
                                              int &channels,
                                              std::string &error_reason) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file.is_open()) {
    error_reason = "unable to open file";
    return nullptr;
  }
  const std::streampos end_pos = file.tellg();
  if (end_pos <= 0 ||
      end_pos > static_cast<std::streampos>(std::numeric_limits<int>::max())) {
    error_reason = "invalid file size";
    return nullptr;
  }
  std::vector<stbi_uc> bytes(static_cast<size_t>(end_pos));
  file.seekg(0, std::ios::beg);
  if (!file.read(reinterpret_cast<char *>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()))) {
    error_reason = "failed reading file bytes";
    return nullptr;
  }
  unsigned char *data = stbi_load_from_memory(
      bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels,
      4);
  if (!data) {
    const char *reason = stbi_failure_reason();
    error_reason = reason ? reason : "unknown image decode error";
  }
  return data;
}

} // namespace

IconTextureCache::~IconTextureCache() = default;

void IconTextureCache::loadAll(const std::string &assetsDir) {
  const std::vector<std::string> requiredIcons = {
      "optional_border",
      "eraser",
      "protection_zone",
      "no_pvp",
      "no_logout",
      "pvp_zone",
      "door_normal",
      "door_locked",
      "door_magic",
      "door_quest",
      "door_normal_alt",
      "window_hatch",
      "window_normal",
      "door_archway",
      "place_creature",
      "place_spawn"};

  const std::vector<std::string> optionalIcons = {
      "circular_1",    "circular_2",    "circular_3",    "circular_4",
      "circular_5",    "circular_6",    "circular_7",    "rectangular_1",
      "rectangular_2", "rectangular_3", "rectangular_4", "rectangular_5",
      "rectangular_6", "rectangular_7"};

  const std::filesystem::path requestedDir = Utils::toUtf8Path(assetsDir);
  const std::vector<std::filesystem::path> fallbackDirs =
      buildAssetDirCandidates(requestedDir);
  const std::filesystem::path resolvedDir =
      resolveAssetsDirectory(requestedDir, fallbackDirs);
  const std::string resolvedDirUtf8 = Utils::fromUtf8Path(resolvedDir);
  spdlog::info("[IconTextureCache] Loading assets from: {}", resolvedDirUtf8);

  auto loadIcon = [&](const std::string &iconName, bool required) {
    const std::string filename = iconName + ".png";
    std::error_code ec;
    std::filesystem::path iconPath = resolvedDir / filename;

    if (!std::filesystem::is_regular_file(iconPath, ec) || ec) {
      iconPath.clear();
      for (const auto &dir : fallbackDirs) {
        if (dir.empty()) {
          continue;
        }
        const auto candidate = dir / filename;
        ec.clear();
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
          iconPath = candidate.lexically_normal();
          break;
        }
      }
    }

    if (iconPath.empty()) {
      if (required) {
        throw std::runtime_error(std::format(
            "[IconTextureCache] Required icon asset not found: {} (searched from: {})",
            filename, resolvedDirUtf8));
      }
      spdlog::warn("[IconTextureCache] Optional icon asset not found: {}", filename);
      return;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    std::string decodeError;
    unsigned char *data =
        loadRgbaFromPath(iconPath, width, height, channels, decodeError);

    if (!data) {
      if (required) {
        throw std::runtime_error(std::format(
            "[IconTextureCache] Failed to load PNG data for icon {}: {}",
            filename, decodeError));
      }
      spdlog::warn("[IconTextureCache] Failed to load PNG data for icon {}: {}",
                   filename, decodeError);
      return;
    }

    // Apply background transparency filter
    makeBackgroundTransparent(data, width, height);

    auto texture = std::make_unique<Rendering::Texture>(
        static_cast<uint32_t>(width), static_cast<uint32_t>(height), data);

    stbi_image_free(data);

    if (!texture->isValid()) {
      if (required) {
        throw std::runtime_error(std::format(
            "[IconTextureCache] Failed to create GPU texture for icon {}",
            filename));
      }
      spdlog::warn("[IconTextureCache] Failed to create GPU texture for icon {}",
                   filename);
      return;
    }

    textures_[iconName] = std::move(texture);
    spdlog::debug("[IconTextureCache] Loaded icon: {} ({}x{})", iconName, width,
                  height);
  };

  for (const auto &iconName : requiredIcons) {
    loadIcon(iconName, true);
  }
  for (const auto &iconName : optionalIcons) {
    loadIcon(iconName, false);
  }

  spdlog::info("[IconTextureCache] Successfully loaded {} icons",
               textures_.size());
}

IconTextureCache::IconInfo IconTextureCache::getIcon(const std::string &name) const {
  auto it = textures_.find(name);
  if (it == textures_.end()) {
    return IconInfo{};
  }

  const auto &tex = it->second;
  return IconInfo{
      (ImTextureID)(intptr_t)tex->id(),
      tex->getWidth(), tex->getHeight()};
}

} // namespace MapEditor::UI
