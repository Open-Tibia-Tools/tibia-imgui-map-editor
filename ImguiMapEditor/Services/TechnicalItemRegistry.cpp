#include "Services/TechnicalItemRegistry.h"

#include "Services/ConfigService.h"

#include <algorithm>
#include <format>
#include <limits>
#include <string>

namespace MapEditor::Services {
namespace {

constexpr size_t kInvalidIndex = 4;

void appendIdVectorToToml(toml::array &arr, const std::vector<uint32_t> &ids) {
  for (uint32_t id : ids) {
    arr.push_back(static_cast<int64_t>(id));
  }
}

std::vector<uint32_t> parseIdArray(const toml::array &arr) {
  std::vector<uint32_t> out;
  out.reserve(arr.size());
  for (const auto &node : arr) {
    if (const auto val = node.value<int64_t>()) {
      if (*val > 0 && *val <= static_cast<int64_t>(
                                  std::numeric_limits<uint32_t>::max())) {
        out.push_back(static_cast<uint32_t>(*val));
      }
    }
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

} // namespace

void TechnicalItemRegistry::CategoryIds::rebuildSets() {
  std::sort(serverIds.begin(), serverIds.end());
  serverIds.erase(std::unique(serverIds.begin(), serverIds.end()),
                  serverIds.end());
  std::sort(clientIds.begin(), clientIds.end());
  clientIds.erase(std::unique(clientIds.begin(), clientIds.end()),
                  clientIds.end());

  serverIdSet.clear();
  serverIdSet.reserve(serverIds.size());
  for (uint32_t id : serverIds) {
    serverIdSet.insert(id);
  }

  clientIdSet.clear();
  clientIdSet.reserve(clientIds.size());
  for (uint32_t id : clientIds) {
    clientIdSet.insert(id);
  }
}

TechnicalItemRegistry::TechnicalItemRegistry() { resetToDefaults(); }

void TechnicalItemRegistry::resetToDefaults() {
  categories_[0] = {.serverIds = {459}, .clientIds = {469}};
  categories_[1] = {.serverIds = {460},
                    .clientIds = {470, 17970, 20028, 34168}};
  categories_[2] = {.serverIds = {1548}, .clientIds = {2187}};
  categories_[3] = {
      .serverIds = {},
      .clientIds = {39092, 39093, 39094, 39095, 39096, 39097, 39098, 39099,
                    39100, 39236, 39367, 39368},
  };
  for (auto &cat : categories_) {
    cat.rebuildSets();
  }
  ++version_;
}

void TechnicalItemRegistry::loadFromConfig(const ConfigService &config) {
  resetToDefaults();
  for (size_t i = 0; i < kCategoryCount; ++i) {
    const std::string_view name = categoryConfigKey(i);
    const std::string serverKey =
        std::format("technical_items.{}.server_ids", name);
    const std::string clientKey =
        std::format("technical_items.{}.client_ids", name);

    bool changed = false;
    if (const auto *arr = config.getArray(serverKey)) {
      categories_[i].serverIds = parseIdArray(*arr);
      changed = true;
    }
    if (const auto *arr = config.getArray(clientKey)) {
      categories_[i].clientIds = parseIdArray(*arr);
      changed = true;
    }
    if (changed) {
      categories_[i].rebuildSets();
      ++version_;
    }
  }
}

void TechnicalItemRegistry::saveToConfig(ConfigService &config) const {
  for (size_t i = 0; i < kCategoryCount; ++i) {
    const std::string_view name = categoryConfigKey(i);
    toml::array serverArr;
    toml::array clientArr;
    appendIdVectorToToml(serverArr, categories_[i].serverIds);
    appendIdVectorToToml(clientArr, categories_[i].clientIds);
    config.setArray(std::format("technical_items.{}.server_ids", name),
                    std::move(serverArr));
    config.setArray(std::format("technical_items.{}.client_ids", name),
                    std::move(clientArr));
  }
}

Core::TileIndicatorType
TechnicalItemRegistry::classify(uint32_t serverId, uint32_t clientId,
                                bool hasOtb) const noexcept {
  if (hasOtb) {
    if (serverId != 0) {
      for (size_t i = 0; i < kCategoryCount; ++i) {
        if (categories_[i].serverIdSet.contains(serverId)) {
          return categoryIndicator(i);
        }
      }
    }
    if (clientId != 0) {
      for (size_t i = 0; i < kCategoryCount; ++i) {
        if (categories_[i].clientIdSet.contains(clientId)) {
          return categoryIndicator(i);
        }
      }
    }
    return Core::TileIndicatorType::None;
  }

  const uint32_t effectiveClientId = (clientId != 0) ? clientId : serverId;
  if (effectiveClientId == 0) {
    return Core::TileIndicatorType::None;
  }
  for (size_t i = 0; i < kCategoryCount; ++i) {
    if (categories_[i].clientIdSet.contains(effectiveClientId)) {
      return categoryIndicator(i);
    }
  }
  return Core::TileIndicatorType::None;
}

bool TechnicalItemRegistry::isInvisibleWall(uint32_t serverId,
                                            uint32_t clientId,
                                            bool hasOtb) const noexcept {
  return classify(serverId, clientId, hasOtb) ==
         Core::TileIndicatorType::TechInvisibleWall;
}

const TechnicalItemRegistry::CategoryIds *
TechnicalItemRegistry::getCategory(Core::TileIndicatorType type) const noexcept {
  const size_t idx = categoryIndex(type);
  return (idx < kCategoryCount) ? &categories_[idx] : nullptr;
}

void TechnicalItemRegistry::setCategoryIds(Core::TileIndicatorType type,
                                           std::vector<uint32_t> serverIds,
                                           std::vector<uint32_t> clientIds) {
  const size_t idx = categoryIndex(type);
  if (idx >= kCategoryCount) {
    return;
  }
  categories_[idx].serverIds = std::move(serverIds);
  categories_[idx].clientIds = std::move(clientIds);
  categories_[idx].rebuildSets();
  ++version_;
}

size_t
TechnicalItemRegistry::categoryIndex(Core::TileIndicatorType type) noexcept {
  switch (type) {
  case Core::TileIndicatorType::TechInvisibleStair:
    return 0;
  case Core::TileIndicatorType::TechInvisibleWalkable:
    return 1;
  case Core::TileIndicatorType::TechInvisibleWall:
    return 2;
  case Core::TileIndicatorType::TechPrimalLight:
    return 3;
  default:
    return kInvalidIndex;
  }
}

std::string_view
TechnicalItemRegistry::categoryConfigKey(size_t index) noexcept {
  switch (index) {
  case 0:
    return "invisible_stairs";
  case 1:
    return "invisible_walkable";
  case 2:
    return "invisible_walls";
  case 3:
    return "primal_lights";
  default:
    return "";
  }
}

Core::TileIndicatorType
TechnicalItemRegistry::categoryIndicator(size_t index) noexcept {
  switch (index) {
  case 0:
    return Core::TileIndicatorType::TechInvisibleStair;
  case 1:
    return Core::TileIndicatorType::TechInvisibleWalkable;
  case 2:
    return Core::TileIndicatorType::TechInvisibleWall;
  case 3:
    return Core::TileIndicatorType::TechPrimalLight;
  default:
    return Core::TileIndicatorType::None;
  }
}

} // namespace MapEditor::Services
