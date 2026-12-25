#pragma once

#include "Domain/Position.h"
#include "Domain/Zones/TileZoneStoreBase.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <imgui.h>
#include <span>
#include <string_view>

namespace MapEditor::UI::ZoneClusterHelpers {

[[nodiscard]] inline bool pointInRect(ImVec2 p, ImVec2 rMin,
                                      ImVec2 rMax) noexcept {
  return p.x >= rMin.x && p.x <= rMax.x && p.y >= rMin.y && p.y <= rMax.y;
}

[[nodiscard]] inline Domain::Position largestClusterAnchor(
    std::span<const Domain::CachedZoneCluster> clusters) noexcept {
  if (clusters.empty()) {
    return {};
  }
  const auto it = std::max_element(
      clusters.begin(), clusters.end(),
      [](const auto &a, const auto &b) { return a.tile_count < b.tile_count; });
  return it->anchor;
}

[[nodiscard]] inline bool clusterMatchesFilter(
    const Domain::CachedZoneCluster &cl, size_t idx, std::string_view needle) {
  std::array<char, 96> buf{};
  const auto resLabel =
      std::format_to_n(buf.data(), buf.size(), "Area #{}", idx + 1);
  if (MapEditor::Utils::containsInsensitive(
          std::string_view(buf.data(),
                           static_cast<size_t>(resLabel.out - buf.data())),
          needle)) {
    return true;
  }
  const auto resShort =
      std::format_to_n(buf.data(), buf.size(), "area {}", idx + 1);
  if (MapEditor::Utils::containsInsensitive(
          std::string_view(buf.data(),
                           static_cast<size_t>(resShort.out - buf.data())),
          needle)) {
    return true;
  }
  const auto resCoords = std::format_to_n(
      buf.data(), buf.size(), "[{}, {}, {}]", cl.anchor.x, cl.anchor.y,
      cl.anchor.z);
  return MapEditor::Utils::containsInsensitive(
      std::string_view(buf.data(),
                       static_cast<size_t>(resCoords.out - buf.data())),
      needle);
}

[[nodiscard]] inline bool anyClusterMatchesFilter(
    std::span<const Domain::CachedZoneCluster> clusters,
    std::string_view needle) {
  for (size_t k = 0; k < clusters.size(); ++k) {
    if (clusterMatchesFilter(clusters[k], k, needle)) {
      return true;
    }
  }
  return false;
}

} // namespace MapEditor::UI::ZoneClusterHelpers
