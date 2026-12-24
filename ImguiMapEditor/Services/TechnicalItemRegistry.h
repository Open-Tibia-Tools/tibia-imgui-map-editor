#pragma once

#include "Core/TileIndicatorTypes.h"

#include <array>
#include <cstdint>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace MapEditor::Services {

class ConfigService;

/**
 * Classifies special "technical" map items (invisible stairs, walkable void,
 * invisible walls, primal light emitters) using configurable server/client IDs
 * persisted under [technical_items.<category>] in config.toml.
 */
class TechnicalItemRegistry {
public:
  struct CategoryIds {
    std::vector<uint32_t> serverIds;
    std::vector<uint32_t> clientIds;
    std::unordered_set<uint32_t> serverIdSet;
    std::unordered_set<uint32_t> clientIdSet;

    void rebuildSets();
  };

  TechnicalItemRegistry();

  void resetToDefaults();
  void loadFromConfig(const ConfigService &config);
  void saveToConfig(ConfigService &config) const;

  [[nodiscard]] Core::TileIndicatorType classify(uint32_t serverId,
                                                 uint32_t clientId,
                                                 bool hasOtb) const noexcept;

  [[nodiscard]] bool isInvisibleWall(uint32_t serverId, uint32_t clientId,
                                     bool hasOtb) const noexcept;

  [[nodiscard]] const CategoryIds *
  getCategory(Core::TileIndicatorType type) const noexcept;

  void setCategoryIds(Core::TileIndicatorType type,
                      std::vector<uint32_t> serverIds,
                      std::vector<uint32_t> clientIds);

  [[nodiscard]] uint64_t getVersion() const noexcept { return version_; }

private:
  static constexpr size_t kCategoryCount = 4;

  [[nodiscard]] static size_t
  categoryIndex(Core::TileIndicatorType type) noexcept;
  [[nodiscard]] static std::string_view
  categoryConfigKey(size_t index) noexcept;
  [[nodiscard]] static Core::TileIndicatorType
  categoryIndicator(size_t index) noexcept;

  // Order defines classification precedence:
  // 0: invisible_stairs, 1: invisible_walkable, 2: invisible_walls, 3: primal_lights
  std::array<CategoryIds, kCategoryCount> categories_{};
  uint64_t version_ = 1;
};

} // namespace MapEditor::Services
