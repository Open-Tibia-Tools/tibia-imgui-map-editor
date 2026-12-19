#pragma once

#include "UI/DTOs/ClientInfo.h"
#include "UI/DTOs/SelectedMapInfo.h"
#include <cstdint>
#include <functional>
#include <imgui.h>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor {
namespace UI {

struct StartupCompatibilityFlags {
  bool compare = false;
  bool otbm_match = false;
  bool major_match = false;
  bool minor_match = false;
};

struct StartupListCardSpec {
  const char *id = "##Card";
  const char *icon = "";
  ImVec4 icon_color{1.0f, 1.0f, 1.0f, 1.0f};
  std::string_view primary_text;
  std::string_view secondary_text;
  ImVec4 secondary_color{0.7f, 0.7f, 0.7f, 1.0f};
  std::string_view badge_text;
  ImVec4 badge_bg_color{0.2f, 0.5f, 0.9f, 1.0f};
  std::string_view tooltip_text;
  bool selected = false;
  bool muted = false;
  bool allow_double_click = false;
};

struct StartupListCardResult {
  bool clicked = false;
  bool double_clicked = false;
};

[[nodiscard]] StartupCompatibilityFlags
computeStartupCompatibility(const SelectedMapInfo &map_info,
                            const ClientInfo &client_info) noexcept;

[[nodiscard]] std::string
formatSupportedOtbmVersions(const std::vector<uint32_t> &raw_versions,
                            uint32_t fallback_raw_otbm);

[[nodiscard]] std::string ellipsizeTextToWidth(std::string_view text,
                                               float max_width,
                                               bool middle = false);

void renderStartupCardHeader(const char *title,
                             std::string_view count_text = {},
                             float right_action_w = 0.0f,
                             const std::function<void()> &right_action = {});

bool beginStartupInfoTable(const char *table_id);

void renderStartupInfoRow(const char *icon, const char *label,
                          std::string_view value, const ImVec4 &value_color,
                          bool wrap_value = false);

void renderStartupInfoSeparator();

void endStartupInfoTable();

StartupListCardResult
renderStartupListCard(const StartupListCardSpec &spec);

} // namespace UI
} // namespace MapEditor
