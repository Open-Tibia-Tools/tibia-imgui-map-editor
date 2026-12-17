#include "AvailableClientsPanel.h"
#include "UI/Core/Theme.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <filesystem>
#include <format>
#include <imgui.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

namespace {

std::string formatPathSubtitle(const std::filesystem::path &client_path,
                               bool files_valid) {
  if (client_path.empty()) {
    return "(Not configured)";
  }
  std::filesystem::path norm = client_path.lexically_normal();
  while (norm.has_parent_path() &&
         (norm.filename().empty() || norm.filename() == ".")) {
    norm = norm.parent_path();
  }
  std::string folder = norm.filename().string();
  if (folder.empty()) {
    folder = norm.string();
  }
  return files_valid ? folder : (folder + " (Missing files)");
}

} // namespace

const char *
AvailableClientsPanel::dataSourceBadge(Domain::ItemDataSource source) noexcept {
  switch (source) {
  case Domain::ItemDataSource::OTB:
    return "OTB";
  case Domain::ItemDataSource::SRV:
    return "SRV";
  case Domain::ItemDataSource::DAT:
    return "DAT";
  case Domain::ItemDataSource::Protobuf:
    return "PROTO";
  }
  return "???";
}

bool AvailableClientsPanel::doesClientMatchMap(
    const Domain::ClientVersion &client,
    const SelectedMapInfo *map_info) noexcept {
  if (!map_info || !map_info->valid) {
    return false;
  }
  if (map_info->is_sec) {
    return client.getDataSource() == Domain::ItemDataSource::SRV;
  }
  return client.getOtbMajor() == map_info->items_major_version &&
         client.getOtbVersion() == map_info->items_minor_version;
}

ClientRowPresentation AvailableClientsPanel::buildRowPresentation(
    const Domain::ClientVersion &client, uint32_t default_index,
    const SelectedMapInfo *map_info) {
  ClientRowPresentation row;
  row.configured = !client.getClientPath().empty();
  row.files_valid = row.configured && client.validateFiles();

  const bool is_default =
      client.isDefault() ||
      (default_index != 0 && client.getIndex() == default_index);
  const bool matches_map = doesClientMatchMap(client, map_info);

  if (is_default && matches_map) {
    row.badge_kind = ClientBadgeKind::DefaultAndMatch;
    row.badge_text = "Default | Match";
  } else if (matches_map) {
    row.badge_kind = ClientBadgeKind::Match;
    row.badge_text = "Match";
  } else if (is_default) {
    row.badge_kind = ClientBadgeKind::Default;
    row.badge_text = "Default";
  }

  const std::string path_status =
      formatPathSubtitle(client.getClientPath(), row.files_valid);
  const char *type_str = dataSourceBadge(client.getDataSource());
  row.subtitle = client.getVersion() > 0
                     ? std::format("{} | {} | {}", client.getVersion(),
                                   type_str, path_status)
                     : std::format("{} | {}", type_str, path_status);
  return row;
}

void AvailableClientsPanel::render() {
  const auto all_versions =
      registry_ ? registry_->getAllVersions()
                : std::vector<const Domain::ClientVersion *>{};
  const uint32_t default_index =
      registry_ ? registry_->getDefaultVersion() : 0u;

  ImGui::TextColored(SC::TextPrimary(), "Available Clients");
  const std::string count_str = std::format("{}", all_versions.size());
  const float count_w = ImGui::CalcTextSize(count_str.c_str()).x;
  ImGui::SameLine(std::max(0.0f, ImGui::GetContentRegionAvail().x - count_w +
                                     ImGui::GetCursorPosX()));
  ImGui::TextColored(SC::TextDim(), "%s", count_str.c_str());

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  ImGui::BeginChild("##ClientsList", ImVec2(0, 0), false);

  const SelectedMapInfo *map_ptr =
      selected_map_info_.has_value() ? &(*selected_map_info_) : nullptr;

  int total_count = 0;
  for (const auto *client : all_versions) {
    if (!client) {
      continue;
    }

    total_count++;
    const uint32_t index = client->getIndex();
    const bool is_selected = (selected_client_index_ == index);
    const auto row = buildRowPresentation(*client, default_index, map_ptr);

    ImGui::PushID(static_cast<int>(index));

    if (is_selected) {
      ImGui::PushStyleColor(ImGuiCol_Header,
                            ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
      ImGui::PushStyleColor(ImGuiCol_HeaderHovered,
                            ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered));
    } else {
      ImGui::PushStyleColor(ImGuiCol_Header,
                            ImGui::GetStyleColorVec4(ImGuiCol_Header));
      ImGui::PushStyleColor(ImGuiCol_HeaderHovered,
                            ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered));
    }

    if (!row.configured) {
      ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.78f);
    }

    const float item_height = 60.0f;
    const ImVec2 item_size(ImGui::GetContentRegionAvail().x, item_height);

    if (ImGui::Selectable("##ClientEntry", is_selected,
                          ImGuiSelectableFlags_AllowDoubleClick, item_size)) {
      selected_client_index_ = index;
      if (on_selection_) {
        on_selection_(index);
      }
    }

    if (ImGui::IsItemHovered()) {
      const std::string path_tip =
          row.configured ? client->getClientPath().string()
                         : std::string("Client path not configured");
      ImGui::SetTooltip("%s (%s)\n%s", client->getName().c_str(),
                        dataSourceBadge(client->getDataSource()),
                        path_tip.c_str());
    }

    if (!row.configured) {
      ImGui::PopStyleVar();
    }

    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - item_height);
    ImGui::Indent(8.0f);

    // Bookmark icon
    ImGui::BeginGroup();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 12.0f);
    ImGui::PushStyleColor(ImGuiCol_Text,
                          row.files_valid ? SC::GOLD : SC::MUTED);
    ImGui::Text(ICON_FA_BOOKMARK);
    ImGui::PopStyleColor();
    ImGui::EndGroup();

    ImGui::SameLine();

    // Client name, badge, and subtitle
    ImGui::BeginGroup();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
    ImGui::TextColored(SC::TextPrimary(), "%s", client->getName().c_str());

    if (row.badge_kind != ClientBadgeKind::None) {
      ImGui::SameLine();
      const ImVec4 badge_col =
          (row.badge_kind == ClientBadgeKind::Default) ? SC::INFO : SC::SAVED;
      ImGui::TextColored(badge_col, "[%s]", row.badge_text.c_str());
    }

    const ImVec4 sub_col =
        (!row.configured || row.files_valid) ? SC::TextDim() : SC::WARNING;
    ImGui::TextColored(sub_col, "%s", row.subtitle.c_str());
    ImGui::EndGroup();

    ImGui::Unindent(8.0f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + item_height - 44);

    ImGui::PopStyleColor(2);
    ImGui::PopID();
    ImGui::Spacing();
  }

  if (total_count == 0) {
    ImGui::Spacing();
    ImGui::TextColored(SC::TextDim(), "No clients in database.");
    ImGui::TextColored(SC::TextDim(), "Use 'Client Config' to add clients.");
  }

  ImGui::EndChild();
}

} // namespace UI
} // namespace MapEditor
