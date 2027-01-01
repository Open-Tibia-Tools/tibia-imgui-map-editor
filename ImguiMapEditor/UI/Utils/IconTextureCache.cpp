#include "IconTextureCache.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <spdlog/spdlog.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/Texture.h"
#include "Services/StoragePaths.h"
#include "Utils/ImageFileLoader.h"
#include "Utils/PathUtf8.h"

namespace MapEditor::UI {

namespace {

void makeBackgroundTransparent(unsigned char *data, int width, int height) {
  if (!data || width <= 0 || height <= 0) return;

  const size_t pixelCount =
      static_cast<size_t>(width) * static_cast<size_t>(height);
  std::vector<uint8_t> visited(pixelCount, 0u);
  std::vector<std::pair<int, int>> queue;
  queue.reserve(pixelCount);

  // Read target background color from top-left corner
  const unsigned char bgR = data[0];
  const unsigned char bgG = data[1];
  const unsigned char bgB = data[2];

  auto pixelIndex = [width](int x, int y) noexcept -> size_t {
    return static_cast<size_t>(y) * static_cast<size_t>(width) +
           static_cast<size_t>(x);
  };

  auto isBackgroundPixel = [&](int x, int y) {
    const size_t idx = pixelIndex(x, y) * 4u;
    const unsigned char r = data[idx + 0u];
    const unsigned char g = data[idx + 1u];
    const unsigned char b = data[idx + 2u];
    const unsigned char a = data[idx + 3u];

    if (a == 0u) return false; // Already transparent
    if (r == bgR && g == bgG && b == bgB) return true;
    if (r == 255u && g == 255u && b == 255u) return true;
    if (r == 255u && g == 0u && b == 255u) return true;
    return false;
  };

  // Add the 4 corners as start points for flood fill
  const std::array<std::pair<int, int>, 4> starts = {
      {{0, 0}, {width - 1, 0}, {0, height - 1}, {width - 1, height - 1}}};

  for (const auto &[sx, sy] : starts) {
    if (sx >= 0 && sx < width && sy >= 0 && sy < height &&
        isBackgroundPixel(sx, sy)) {
      const size_t idx = pixelIndex(sx, sy);
      if (!visited[idx]) {
        visited[idx] = 1u;
        queue.emplace_back(sx, sy);
      }
    }
  }

  constexpr std::array<int, 4> kDx = {-1, 1, 0, 0};
  constexpr std::array<int, 4> kDy = {0, 0, -1, 1};
  size_t head = 0;
  while (head < queue.size()) {
    const auto [cx, cy] = queue[head++];
    data[pixelIndex(cx, cy) * 4u + 3u] = 0u;

    for (size_t i = 0; i < kDx.size(); ++i) {
      const int nx = cx + kDx[i];
      const int ny = cy + kDy[i];
      if (nx >= 0 && nx < width && ny >= 0 && ny < height) {
        const size_t nidx = pixelIndex(nx, ny);
        if (!visited[nidx] && isBackgroundPixel(nx, ny)) {
          visited[nidx] = 1u;
          queue.emplace_back(nx, ny);
        }
      }
    }
  }
}

std::vector<std::filesystem::path> buildAssetDirCandidates(
    const std::filesystem::path &requestedDir,
    const Services::StoragePaths &storage_paths) {
  std::vector<std::filesystem::path> candidates;
  const auto exeDir = storage_paths.getExecutableDir();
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

constexpr std::array<Core::TileIndicatorType, 8> kDoorIndicators = {{
    Core::TileIndicatorType::DoorNormal,
    Core::TileIndicatorType::DoorNormalAlt,
    Core::TileIndicatorType::DoorLocked,
    Core::TileIndicatorType::DoorQuest,
    Core::TileIndicatorType::DoorMagic,
    Core::TileIndicatorType::DoorArchway,
    Core::TileIndicatorType::DoorWindow,
    Core::TileIndicatorType::DoorHatchWindow,
}};

[[nodiscard]] constexpr size_t
doorIndicatorIndex(Core::TileIndicatorType type) noexcept {
  return static_cast<size_t>(static_cast<uint8_t>(type) -
                             static_cast<uint8_t>(
                                 Core::TileIndicatorType::DoorNormal));
}

} // namespace

IconTextureCache::~IconTextureCache() = default;

void IconTextureCache::clear() noexcept {
  small_indicator_icons_.fill(IconInfo{});
  textures_.clear();
}

void IconTextureCache::loadAll(const std::string &assetsDir,
                               Rendering::GpuDevice *device,
                               const Services::StoragePaths &storage_paths) {
  clear();
  constexpr std::array<std::string_view, 25> requiredIcons = {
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
      "door_normal_small",
      "door_normal_alt_small",
      "door_locked_small",
      "door_quest_small",
      "door_magic_small",
      "door_archway_small",
      "window_normal_small",
      "window_hatch_small",
      "place_creature",
      "place_spawn",
      "place_npc_spawn"};

  constexpr std::array<std::string_view, 14> optionalIcons = {
      "circular_1",    "circular_2",    "circular_3",    "circular_4",
      "circular_5",    "circular_6",    "circular_7",    "rectangular_1",
      "rectangular_2", "rectangular_3", "rectangular_4", "rectangular_5",
      "rectangular_6", "rectangular_7"};

  const std::filesystem::path requestedDir =
      ::MapEditor::Utils::toUtf8Path(assetsDir);
  const std::vector<std::filesystem::path> fallbackDirs =
      buildAssetDirCandidates(requestedDir, storage_paths);
  const std::filesystem::path resolvedDir =
      resolveAssetsDirectory(requestedDir, fallbackDirs);
  const std::string resolvedDirUtf8 =
      ::MapEditor::Utils::fromUtf8Path(resolvedDir);
  spdlog::info("[IconTextureCache] Loading assets from: {}", resolvedDirUtf8);

  if (!device || !device->isValid()) {
    spdlog::warn("[IconTextureCache] GpuDevice not initialized; skipping GPU "
                 "texture upload for '{}'",
                 resolvedDirUtf8);
    return;
  }

  auto loadIcon = [&](std::string_view iconName, bool required) {
    const std::string filename = std::format("{}.png", iconName);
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

    auto loaded = ::MapEditor::Utils::loadRgbaImageFromFile(iconPath);

    if (!loaded.ok()) {
      if (required) {
        throw std::runtime_error(std::format(
            "[IconTextureCache] Failed to load PNG data for icon {}: {}",
            filename, loaded.error));
      }
      spdlog::warn("[IconTextureCache] Failed to load PNG data for icon {}: {}",
                   filename, loaded.error);
      return;
    }

    // Apply background transparency filter
    makeBackgroundTransparent(loaded.image.data(), loaded.image.width,
                              loaded.image.height);

    auto texture = std::make_unique<Rendering::Texture>(
        *device, static_cast<uint32_t>(loaded.image.width),
        static_cast<uint32_t>(loaded.image.height), loaded.image.data());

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

    textures_.emplace(std::string(iconName), std::move(texture));
    spdlog::debug("[IconTextureCache] Loaded icon: {} ({}x{})", iconName,
                  loaded.image.width, loaded.image.height);
  };

  for (const std::string_view iconName : requiredIcons) {
    loadIcon(iconName, true);
  }
  for (const std::string_view iconName : optionalIcons) {
    loadIcon(iconName, false);
  }

  for (const Core::TileIndicatorType type : kDoorIndicators) {
    const std::string_view name = smallIconNameForIndicator(type);
    if (!name.empty()) {
      small_indicator_icons_[doorIndicatorIndex(type)] =
          getIcon(std::string(name));
    }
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
  return IconInfo{tex->textureHandle(), tex->getWidth(), tex->getHeight()};
}

IconTextureCache::IconInfo IconTextureCache::getSmallIndicatorIcon(
    Core::TileIndicatorType type) const noexcept {
  if (!Core::isDoorIndicator(type)) {
    return IconInfo{};
  }
  return small_indicator_icons_[doorIndicatorIndex(type)];
}

} // namespace MapEditor::UI
