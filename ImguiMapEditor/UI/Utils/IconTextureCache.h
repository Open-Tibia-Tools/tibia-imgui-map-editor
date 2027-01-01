#pragma once

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

#include "Core/TextureHandle.h"
#include "Core/TileIndicatorTypes.h"
#include "Rendering/Core/Texture.h"
#include "Services/StoragePaths.h"

namespace MapEditor::Rendering {
class GpuDevice;
}

namespace MapEditor::UI {

/**
 * RAII cache for UI icon textures loaded from PNG files.
 * Ensures textures are loaded once, owned safely, and cleaned up correctly.
 */
class IconTextureCache {
public:
  IconTextureCache() = default;
  ~IconTextureCache();

  // Non-copyable
  IconTextureCache(const IconTextureCache &) = delete;
  IconTextureCache &operator=(const IconTextureCache &) = delete;

  // Moveable
  IconTextureCache(IconTextureCache &&) noexcept = default;
  IconTextureCache &operator=(IconTextureCache &&) noexcept = default;

  /**
   * Load all required tool PNG assets from the specified folder.
   * Throws std::runtime_error on failure.
   */
  void loadAll(
      const std::string &assetsDir, Rendering::GpuDevice *device = nullptr,
      const Services::StoragePaths &storage_paths = Services::StoragePaths{});

  /**
   * Release all cached GPU icon textures.
   */
  void clear() noexcept;

  struct IconInfo {
    Core::TextureHandle texture{};
    uint32_t width = 0;
    uint32_t height = 0;
  };

  /**
   * Get loaded icon info by name (e.g. "eraser", "protection_zone").
   * Returns empty/null IconInfo if the icon was not loaded.
   */
  IconInfo getIcon(const std::string &name) const;

  [[nodiscard]] static constexpr std::string_view
  smallIconNameForIndicator(Core::TileIndicatorType type) noexcept {
    switch (type) {
    case Core::TileIndicatorType::DoorNormal:
      return "door_normal_small";
    case Core::TileIndicatorType::DoorNormalAlt:
      return "door_normal_alt_small";
    case Core::TileIndicatorType::DoorLocked:
      return "door_locked_small";
    case Core::TileIndicatorType::DoorQuest:
      return "door_quest_small";
    case Core::TileIndicatorType::DoorMagic:
      return "door_magic_small";
    case Core::TileIndicatorType::DoorArchway:
      return "door_archway_small";
    case Core::TileIndicatorType::DoorWindow:
      return "window_normal_small";
    case Core::TileIndicatorType::DoorHatchWindow:
      return "window_hatch_small";
    default:
      return {};
    }
  }

  /**
   * O(1) allocation-free lookup for a cached 16x16 small indicator icon.
   * Returns empty IconInfo if the indicator has no small icon or is unloaded.
   */
  [[nodiscard]] IconInfo
  getSmallIndicatorIcon(Core::TileIndicatorType type) const noexcept;

private:
  static constexpr size_t kDoorIndicatorCount = 8;

  std::unordered_map<std::string, std::unique_ptr<Rendering::Texture>> textures_;
  std::array<IconInfo, kDoorIndicatorCount> small_indicator_icons_{};
};

} // namespace MapEditor::UI
