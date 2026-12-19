#include "AvailableClientsPanel.h"
#include "Services/StoragePaths.h"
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

constexpr uint32_t kOtbmVersionV5Raw = 4u;

bool isOtbmV5ProtobufMatch(Domain::ItemDataSource source,
                           const SelectedMapInfo &map_info) noexcept {
  return source == Domain::ItemDataSource::Protobuf &&
         map_info.otbm_version == kOtbmVersionV5Raw &&
         ((map_info.items_major_version == 0u &&
           map_info.items_minor_version == 0u) ||
          (map_info.items_major_version == 4u &&
           map_info.items_minor_version == 4u));
}

std::string extractFolderLeaf(const std::filesystem::path &path) {
  std::filesystem::path norm = path.lexically_normal();
  while (norm.has_parent_path() &&
         (norm.filename().empty() || norm.filename() == ".")) {
    norm = norm.parent_path();
  }
  std::string folder = norm.filename().string();
  if (folder.empty()) {
    folder = norm.string();
  }
  return folder;
}

std::string formatFolderLabel(const Domain::ClientVersion &client,
                              bool configured, bool files_valid) {
  if (!configured) {
    return "(Not configured)";
  }
  std::string folder;
  if (!client.getClientPath().empty()) {
    folder = extractFolderLeaf(client.getClientPath());
  } else {
    const auto explicit_ref =
        (client.getDataSource() == Domain::ItemDataSource::Protobuf)
            ? client.getCatalogPath()
            : client.getDatPath();
    folder = explicit_ref.empty()
                 ? std::string("Explicit files")
                 : extractFolderLeaf(explicit_ref.parent_path());
  }
  return files_valid ? folder : (folder + " (Missing files)");
}

std::string formatTooltipPath(const Domain::ClientVersion &client,
                              bool configured) {
  if (!configured) {
    return "Client path not configured";
  }
  if (!client.getClientPath().empty()) {
    return client.getClientPath().string();
  }
  const auto explicit_ref =
      (client.getDataSource() == Domain::ItemDataSource::Protobuf)
          ? client.getCatalogPath()
          : client.getDatPath();
  return explicit_ref.empty() ? std::string("Explicit file paths")
                              : explicit_ref.string();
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
  if (isOtbmV5ProtobufMatch(client.getDataSource(), *map_info)) {
    return true;
  }
  return client.getOtbMajor() == map_info->items_major_version &&
         client.getOtbVersion() == map_info->items_minor_version;
}

bool AvailableClientsPanel::doesClientMatchMap(
    const ClientRowCache &row, const SelectedMapInfo *map_info) noexcept {
  if (!map_info || !map_info->valid) {
    return false;
  }
  if (map_info->is_sec) {
    return row.data_source == Domain::ItemDataSource::SRV;
  }
  if (isOtbmV5ProtobufMatch(row.data_source, *map_info)) {
    return true;
  }
  return row.otb_major == map_info->items_major_version &&
         row.otb_minor == map_info->items_minor_version;
}

ClientRowCache AvailableClientsPanel::buildRowCache(
    const Domain::ClientVersion &client, uint32_t default_index,
    const std::filesystem::path &data_root) {
  ClientRowCache cache;
  cache.index = client.getIndex();
  cache.version = client.getVersion();
  cache.otb_major = client.getOtbMajor();
  cache.otb_minor = client.getOtbVersion();
  cache.data_source = client.getDataSource();
  cache.name = client.getName();
  cache.configured = client.isConfigured();
  const auto resolved_root = data_root.empty()
                                 ? Services::StoragePaths::getBundledDataDir()
                                 : data_root;
  cache.files_valid = cache.configured && client.validateFiles(resolved_root);
  cache.is_default =
      client.isDefault() ||
      (default_index != 0 && client.getIndex() == default_index);
  cache.folder_label =
      formatFolderLabel(client, cache.configured, cache.files_valid);
  cache.full_path_tooltip = formatTooltipPath(client, cache.configured);
  return cache;
}

ClientRowPresentation AvailableClientsPanel::buildRowPresentation(
    const ClientRowCache &cache, const SelectedMapInfo *map_info) {
  ClientRowPresentation row;
  row.configured = cache.configured;
  row.files_valid = cache.files_valid;

  const bool matches_map = doesClientMatchMap(cache, map_info);
  if (cache.is_default && matches_map) {
    row.badge_kind = ClientBadgeKind::DefaultAndMatch;
    row.badge_text = "Default | Match";
  } else if (matches_map) {
    row.badge_kind = ClientBadgeKind::Match;
    row.badge_text = "Match";
  } else if (cache.is_default) {
    row.badge_kind = ClientBadgeKind::Default;
    row.badge_text = "Default";
  }

  const char *type_str = dataSourceBadge(cache.data_source);
  row.subtitle = cache.version > 0
                     ? std::format("{} | {} | {}", cache.version, type_str,
                                   cache.folder_label)
                     : std::format("{} | {}", type_str, cache.folder_label);
  return row;
}

ClientRowPresentation AvailableClientsPanel::buildRowPresentation(
    const Domain::ClientVersion &client, uint32_t default_index,
    const SelectedMapInfo *map_info) {
  const auto cache = buildRowCache(client, default_index);
  return buildRowPresentation(cache, map_info);
}

void AvailableClientsPanel::render() {
  const ImGuiStyle &style = ImGui::GetStyle();

  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::HeaderText(), "Available Clients");

  const std::string count_str = std::format("{}", cached_rows_.size());
  const float count_w = ImGui::CalcTextSize(count_str.c_str()).x;
  const float refresh_w = ImGui::GetFrameHeight();
  const float right_cluster_w = count_w + style.ItemSpacing.x + refresh_w;
  const float right_x =
      ImGui::GetCursorPosX() +
      std::max(0.0f, ImGui::GetContentRegionAvail().x - right_cluster_w);
  ImGui::SameLine(right_x);
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::MutedText(), "%s", count_str.c_str());

  ImGui::SameLine(0.0f, style.ItemSpacing.x);
  if (ImGui::Button(ICON_FA_ARROWS_ROTATE "##RefreshClients",
                    ImVec2(refresh_w, refresh_w))) {
    if (on_refresh_) {
      on_refresh_();
    }
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Refresh client file status and recent maps");
  }

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  ImGui::BeginChild("##ClientsList", ImVec2(0, 0), false);

  const SelectedMapInfo *map_ptr =
      selected_map_info_.has_value() ? &(*selected_map_info_) : nullptr;

  const float frame_h = ImGui::GetFrameHeight();
  const float line_h = ImGui::GetTextLineHeightWithSpacing();
  const float pad_x = style.FramePadding.x * 2.0f;
  const float pad_y = style.FramePadding.y * 1.5f;
  const float item_height =
      std::max(frame_h * 2.4f, line_h * 2.0f + pad_y * 2.0f);

  for (const auto &cache : cached_rows_) {
    const uint32_t index = cache.index;
    const bool is_selected = (selected_client_index_ == index);
    const auto row = buildRowPresentation(cache, map_ptr);

    ImGui::PushID(static_cast<int>(index));

    const ImVec4 header_col =
        is_selected ? ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive)
                    : ImGui::GetStyleColorVec4(ImGuiCol_Header);
    ImGui::PushStyleColor(ImGuiCol_Header, header_col);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered,
                          ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered));

    const float row_alpha =
        row.configured ? style.Alpha : style.Alpha * 0.78f;
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, row_alpha);

    const ImVec2 card_start = ImGui::GetCursorPos();
    const ImVec2 item_size(ImGui::GetContentRegionAvail().x, item_height);

    if (ImGui::Selectable("##ClientEntry", is_selected,
                          ImGuiSelectableFlags_AllowDoubleClick, item_size)) {
      selected_client_index_ = index;
      if (on_selection_) {
        on_selection_(index);
      }
    }

    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("%s (%s)\n%s", cache.name.c_str(),
                        dataSourceBadge(cache.data_source),
                        cache.full_path_tooltip.c_str());
    }

    ImGui::PopStyleVar();

    const ImVec2 after_selectable = ImGui::GetCursorPos();

    // Bookmark status icon (vertically centered inside card)
    const float icon_y =
        card_start.y + (item_height - ImGui::GetTextLineHeight()) * 0.5f;
    ImGui::SetCursorPos(ImVec2(card_start.x + pad_x, icon_y));
    const ImVec4 icon_col = row.files_valid
                                ? SC::SuccessText()
                                : (row.configured ? SC::WarningText()
                                                  : SC::MutedText());
    ImGui::TextColored(icon_col, "%s", ICON_FA_BOOKMARK);

    // Client name, badge, and subtitle
    const float text_x =
        card_start.x + pad_x + ImGui::CalcTextSize(ICON_FA_BOOKMARK).x +
        style.ItemSpacing.x;
    ImGui::SetCursorPos(ImVec2(text_x, card_start.y + pad_y));
    ImGui::BeginGroup();
    ImGui::TextColored(SC::TextPrimary(), "%s", cache.name.c_str());

    if (row.badge_kind != ClientBadgeKind::None) {
      ImGui::SameLine();
      const ImVec4 badge_col = (row.badge_kind == ClientBadgeKind::Default)
                                   ? SC::InfoText()
                                   : SC::SuccessText();
      ImGui::TextColored(badge_col, "[%s]", row.badge_text.c_str());
    }

    const ImVec4 sub_col = (!row.configured || row.files_valid)
                               ? SC::MutedText()
                               : SC::WarningText();
    ImGui::TextColored(sub_col, "%s", row.subtitle.c_str());
    ImGui::EndGroup();

    ImGui::SetCursorPos(after_selectable);

    ImGui::PopStyleColor(2);
    ImGui::PopID();
    ImGui::Spacing();
  }

  if (cached_rows_.empty()) {
    ImGui::Spacing();
    ImGui::TextColored(SC::MutedText(), "No clients in database.");
    ImGui::TextColored(SC::MutedText(), "Use 'Client Config' to add clients.");
  }

  ImGui::EndChild();
}

} // namespace UI
} // namespace MapEditor
