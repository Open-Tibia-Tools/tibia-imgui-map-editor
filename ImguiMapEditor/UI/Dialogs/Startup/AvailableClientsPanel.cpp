#include "AvailableClientsPanel.h"
#include "Services/StoragePaths.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/Startup/StartupUiHelpers.h"
#include "Utils/PathUtf8.h"
#include <IconsFontAwesome6.h>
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
  while (norm.has_parent_path() && norm.parent_path() != norm &&
         (norm.filename().empty() || norm.filename() == ".")) {
    norm = norm.parent_path();
  }
  std::string folder = Utils::fromUtf8Path(norm.filename());
  if (folder.empty()) {
    folder = Utils::fromUtf8Path(norm);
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
    return Utils::fromUtf8Path(client.getClientPath());
  }
  const auto explicit_ref =
      (client.getDataSource() == Domain::ItemDataSource::Protobuf)
          ? client.getCatalogPath()
          : client.getDatPath();
  return explicit_ref.empty() ? std::string("Explicit file paths")
                              : Utils::fromUtf8Path(explicit_ref);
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
  const std::string count_str = std::format("{}", cached_rows_.size());
  const float refresh_w = ImGui::GetFrameHeight();

  renderStartupCardHeader("Available Clients", count_str, refresh_w, [&]() {
    if (ImGui::Button(ICON_FA_ARROWS_ROTATE "##RefreshClients",
                      ImVec2(refresh_w, refresh_w))) {
      if (on_refresh_) {
        on_refresh_();
      }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Refresh client file status and recent maps");
    }
  });

  ImGui::BeginChild("##ClientsList", ImVec2(0, 0), false);

  const SelectedMapInfo *map_ptr =
      selected_map_info_.has_value() ? &(*selected_map_info_) : nullptr;

  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                      ImVec2(style.ItemSpacing.x, 4.0f));
  for (const auto &cache : cached_rows_) {
    const uint32_t index = cache.index;
    const bool is_selected = (selected_client_index_ == index);
    const auto row = buildRowPresentation(cache, map_ptr);

    ImGui::PushID(static_cast<int>(index));

    const std::string tooltip =
        std::format("{} ({})\n{}", cache.name,
                    dataSourceBadge(cache.data_source),
                    cache.full_path_tooltip);

    StartupListCardSpec spec;
    spec.id = "##ClientEntry";
    spec.icon = ICON_FA_HARD_DRIVE;
    spec.icon_color = row.files_valid
                          ? SC::SuccessText()
                          : (row.configured ? SC::WarningText()
                                            : SC::MutedText());
    spec.primary_text = cache.name;
    spec.secondary_text = row.subtitle;
    spec.secondary_color = (!row.configured || row.files_valid)
                               ? SC::MutedText()
                               : SC::WarningText();
    if (row.badge_kind != ClientBadgeKind::None) {
      spec.badge_text = row.badge_text;
      spec.badge_bg_color = (row.badge_kind == ClientBadgeKind::Default)
                                ? SC::INFO
                                : ImVec4(0.13f, 0.55f, 0.28f, 1.0f);
    }
    spec.tooltip_text = tooltip;
    spec.selected = is_selected;
    spec.muted = !row.configured;
    spec.allow_double_click = false;

    const auto card_res = renderStartupListCard(spec);
    if (card_res.clicked) {
      selected_client_index_ = index;
      if (on_selection_) {
        on_selection_(index);
      }
    }

    ImGui::PopID();
  }
  ImGui::PopStyleVar();

  if (cached_rows_.empty()) {
    ImGui::Spacing();
    ImGui::TextColored(SC::MutedText(), "No clients in database.");
    ImGui::TextColored(SC::MutedText(), "Use 'Client Config' to add clients.");
  }

  ImGui::EndChild();
}

} // namespace UI
} // namespace MapEditor
