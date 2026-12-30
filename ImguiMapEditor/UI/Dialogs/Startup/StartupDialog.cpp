#include "StartupDialog.h"
#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/Startup/StartupUiHelpers.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/FeedbackBanner.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <spdlog/spdlog.h>
#include <string_view>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

namespace {

float calcToolbarButtonWidth(const char *label, const ImGuiStyle &style, float min_w = 112.0f) {
  return std::max(min_w, ImGui::CalcTextSize(label).x + style.FramePadding.x * 2.0f + 16.0f);
}

} // namespace

void StartupDialog::initialize(Services::ClientVersionRegistry *registry,
                               Services::ConfigService *config) {
  registry_ = registry;
  config_ = config;

  new_map_dialog_.initialize(registry);
  new_map_dialog_.setOnConfirm([this](const NewMapPanel::State &config_state) {
    pending_result_.action = Action::NewMapConfirmed;
    pending_result_.new_map_config = config_state;
  });

  available_clients_panel_.setRegistry(registry);
  available_clients_panel_.setSelectionCallback([this](uint32_t index) {
    pending_result_.action = Action::SelectClient;
    pending_result_.selected_client_index = index;
  });
  available_clients_panel_.setRefreshCallback([this]() {
    pending_result_.action = Action::RefreshClients;
  });

  recent_maps_panel_.setSelectionCallback(
      [this](int index, const RecentMapEntry &entry) {
        selected_recent_index_ = index;
        pending_result_.action = Action::SelectRecentMap;
        pending_result_.selected_path = entry.path;
        pending_result_.selected_index = index;
      });

  recent_maps_panel_.setDoubleClickCallback(
      [this](int /*index*/, const RecentMapEntry &entry) {
        if (entry.exists && canLoadNow()) {
          pending_result_.action = Action::LoadMap;
        }
      });

  recent_maps_panel_.setRemoveCallback(
      [this](const std::filesystem::path &path) {
        pending_result_.action = Action::RemoveRecentMap;
        pending_result_.selected_path = path;
      });

  recent_maps_panel_.setClearMissingCallback([this]() {
    pending_result_.action = Action::ClearMissingRecentMaps;
  });

  recent_maps_panel_.setOpenFolderCallback(
      [this](const std::filesystem::path &path) {
        pending_result_.action = Action::OpenRecentFolder;
        pending_result_.selected_path = path;
      });

  spdlog::info("StartupDialog initialized");
}

StartupDialog::Result StartupDialog::consumeResult() {
  Result result = pending_result_;
  pending_result_ = {};
  return result;
}

void StartupDialog::setSelectedMapInfo(const SelectedMapInfo &info) {
  selected_map_info_ = info;
}

void StartupDialog::setClientInfo(const ClientInfo &info) {
  client_info_ = info;
}

void StartupDialog::setSignatureMismatch(bool mismatch,
                                         const std::string &message) {
  signature_mismatch_ = mismatch;
  signature_mismatch_message_ = message;
  if (!mismatch) {
    ignore_signatures_ = false;
  }
}

void StartupDialog::setIgnoreSignatures(bool ignore) {
  ignore_signatures_ = ignore;
}

void StartupDialog::setLoadEnabled(bool enabled) { load_enabled_ = enabled; }

void StartupDialog::setClientNotConfigured(bool not_configured) {
  client_not_configured_ = not_configured;
}

void StartupDialog::setManualClientOverride(bool manual) {
  manual_client_override_ = manual;
}

void StartupDialog::setSelectedMapMissing(bool missing) {
  selected_map_missing_ = missing;
}

void StartupDialog::setStatusMessage(const std::string &message) {
  status_message_ = message;
}

void StartupDialog::setLoadError(std::string message) {
  load_error_message_ = std::move(message);
}

void StartupDialog::clearLoadError() noexcept {
  load_error_message_.clear();
}

bool StartupDialog::canLoadNow() const {
  return selected_map_info_.valid && !selected_map_missing_ &&
         !client_not_configured_ && (load_enabled_ || ignore_signatures_);
}

void StartupDialog::setSelectedIndex(int index) {
  selected_recent_index_ = index;
}

void StartupDialog::setCachedClients(std::vector<ClientRowCache> rows) {
  available_clients_panel_.setCachedRows(std::move(rows));
}

void StartupDialog::render(const std::vector<RecentMapEntry> &recent_maps,
                           uint32_t matched_client_index) {
  const ImGuiIO &io = ImGui::GetIO();
  const ImGuiStyle &style = ImGui::GetStyle();

  const ImVec2 default_size(1280.0f, 720.0f);
  const ImVec2 center(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(default_size, ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(900.0f, 550.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));

  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 12.0f));

  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
  const std::string window_title = std::format("Tibia Map Editor v{}###StartupDialog", Config::APP_VERSION);

  if (ImGui::Begin(window_title.c_str(), nullptr, flags)) {
    const float section_gap = 10.0f;
    const float btn_h = std::max(32.0f, ImGui::GetFrameHeight() + 8.0f);
    const float footer_total_h = section_gap * 2.0f + 1.0f + btn_h;

    renderToolbar();
    if (const float gap = std::max(0.0f, section_gap - style.ItemSpacing.y); gap > 0.0f) {
      ImGui::Dummy(ImVec2(0.0f, gap));
    }

    if (!load_error_message_.empty()) {
      const auto banner = Widgets::renderFeedbackBanner({
          .severity = Core::UserFeedback::Severity::Error,
          .message = load_error_message_,
          .title = "Failed to Load Map",
          .action_label = "Dismiss",
          .action_tooltip = "Dismiss this error message",
          .id = "##StartupLoadErrorBanner",
      });
      if (banner.action_clicked) {
        load_error_message_.clear();
      }
      if (const float gap = std::max(0.0f, section_gap - style.ItemSpacing.y);
          gap > 0.0f) {
        ImGui::Dummy(ImVec2(0.0f, gap));
      }
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float main_height = std::max(140.0f, avail.y - footer_total_h - style.ItemSpacing.y);
    const float col_gap = 10.0f;
    const float panel_width = std::max(120.0f, std::floor((avail.x - col_gap * 3.0f) * 0.25f));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
    const ImGuiChildFlags card_flags = ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding;

    if (ImGui::BeginChild("##RecentMaps", ImVec2(panel_width, main_height), card_flags, ImGuiWindowFlags_NoScrollbar)) {
      renderRecentMapsPanel(recent_maps);
    }
    ImGui::EndChild();
    ImGui::SameLine(0.0f, col_gap);

    if (ImGui::BeginChild("##MapInfo", ImVec2(panel_width, main_height), card_flags, ImGuiWindowFlags_NoScrollbar)) {
      renderSelectedMapPanel();
    }
    ImGui::EndChild();
    ImGui::SameLine(0.0f, col_gap);

    if (ImGui::BeginChild("##ClientInfo", ImVec2(panel_width, main_height), card_flags, ImGuiWindowFlags_NoScrollbar)) {
      renderClientInfoPanel();
    }
    ImGui::EndChild();
    ImGui::SameLine(0.0f, col_gap);

    if (ImGui::BeginChild("##RecentClients", ImVec2(0.0f, main_height), card_flags, ImGuiWindowFlags_NoScrollbar)) {
      renderRecentClientsPanel(matched_client_index);
    }
    ImGui::EndChild();

    ImGui::PopStyleVar();
    renderFooter(footer_total_h, btn_h);
  }
  ImGui::End();

  ImGui::PopStyleVar(4);

  if (show_new_map_modal_) {
    new_map_dialog_.show();
    show_new_map_modal_ = false;
  }
  new_map_dialog_.render();
}

void StartupDialog::renderToolbar() {
  const ImGuiStyle &style = ImGui::GetStyle();
  const float btn_h = std::max(32.0f, ImGui::GetFrameHeight() + 8.0f);
  const float pad_x = 10.0f;
  const float pad_y = 8.0f;
  const float btn_gap = 8.0f;
  const float toolbar_h = btn_h + pad_y * 2.0f;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad_x, pad_y));
  const ImGuiChildFlags card_flags =
      ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding;
  if (ImGui::BeginChild("##ToolbarCard", ImVec2(0.0f, toolbar_h), card_flags,
                        ImGuiWindowFlags_NoScrollbar |
                            ImGuiWindowFlags_NoScrollWithMouse)) {
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float row_start_x = ImGui::GetCursorPosX();

    const char *new_label = ICON_FA_FILE " New Map";
    const char *browse_label = ICON_FA_FOLDER_OPEN " Browse Map";
    const char *sec_label = ICON_FA_MAGNIFYING_GLASS " Browse .sec";
    const char *cfg_label = ICON_FA_SLIDERS " Client Config";
    const char *prefs_label = ICON_FA_GEAR " Preferences";

    const float new_w = calcToolbarButtonWidth(new_label, style, 108.0f);
    const float browse_w = calcToolbarButtonWidth(browse_label, style, 120.0f);
    const float sec_w = calcToolbarButtonWidth(sec_label, style, 118.0f);
    const float cfg_w = calcToolbarButtonWidth(cfg_label, style, 122.0f);
    const float prefs_w = calcToolbarButtonWidth(prefs_label, style, 118.0f);

    // Left cluster: map creation & opening
    if (ImGui::Button(new_label, ImVec2(new_w, btn_h))) {
      pending_result_.action = Action::NewMap;
    }
    Utils::SetTooltipOnHover("Create a blank map using a configured client version");

    ImGui::SameLine(0.0f, btn_gap);
    if (ImGui::Button(browse_label, ImVec2(browse_w, btn_h))) {
      pending_result_.action = Action::BrowseMap;
    }
    Utils::SetTooltipOnHover("Open an OTBM map file from disk");

    ImGui::SameLine(0.0f, btn_gap);
    if (ImGui::Button(sec_label, ImVec2(sec_w, btn_h))) {
      pending_result_.action = Action::BrowseSecMap;
    }
    Utils::SetTooltipOnHover("Open a legacy .sec sector map folder from disk");

    const float left_end_x = row_start_x + new_w + btn_gap + browse_w + btn_gap + sec_w + btn_gap;
    const float right_total_w = cfg_w + btn_gap + prefs_w;
    ImGui::SameLine(std::max(left_end_x, row_start_x + avail_w - right_total_w));
    if (ImGui::Button(cfg_label, ImVec2(cfg_w, btn_h))) { pending_result_.action = Action::ClientConfiguration; }
    Utils::SetTooltipOnHover("Manage client asset paths, versions, and signatures");
    ImGui::SameLine(0.0f, btn_gap);
    if (ImGui::Button(prefs_label, ImVec2(prefs_w, btn_h))) { pending_result_.action = Action::Preferences; }
    Utils::SetTooltipOnHover("Configure editor preferences, rendering, and theme");
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();
}

void StartupDialog::renderRecentMapsPanel(
    const std::vector<RecentMapEntry> &entries) {
  recent_maps_panel_.setSelectedIndex(selected_recent_index_);
  recent_maps_panel_.setLoadEnabled(canLoadNow());
  recent_maps_panel_.render(entries);
  selected_recent_index_ = recent_maps_panel_.getSelectedIndex();
}

void StartupDialog::renderSelectedMapPanel() {
  selected_map_panel_.setMapInfo(selected_map_info_);
  selected_map_panel_.setCompatibility(
      computeStartupCompatibility(selected_map_info_, client_info_));
  selected_map_panel_.render();
}

void StartupDialog::renderClientInfoPanel() {
  client_info_panel_.setClientInfo(client_info_);
  client_info_panel_.setMapInfo(selected_map_info_);
  client_info_panel_.setCompatibility(
      computeStartupCompatibility(selected_map_info_, client_info_));
  client_info_panel_.setClientNotConfigured(client_not_configured_);
  client_info_panel_.render();
}

void StartupDialog::renderRecentClientsPanel(uint32_t selected_client_index) {
  available_clients_panel_.setSelectedIndex(selected_client_index);
  available_clients_panel_.setSelectedMapInfo(selected_map_info_);
  available_clients_panel_.render();
}

void StartupDialog::renderFooter(float footer_total_h, float btn_h) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const float section_gap = 10.0f;
  const float row_top = section_gap * 2.0f + 1.0f;

  ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));

  if (ImGui::BeginChild("##Footer", ImVec2(0.0f, footer_total_h),
                        ImGuiChildFlags_None,
                        ImGuiWindowFlags_NoScrollbar |
                            ImGuiWindowFlags_NoScrollWithMouse)) {
    const ImVec2 win_screen = ImGui::GetWindowPos();
    const float footer_w = ImGui::GetContentRegionAvail().x;
    const float sep_y = std::floor(win_screen.y + section_gap) + 0.5f;
    ImGui::GetWindowDrawList()->AddLine(
        ImVec2(win_screen.x, sep_y), ImVec2(win_screen.x + footer_w, sep_y),
        ImGui::GetColorU32(ImGuiCol_Border), 1.0f);

    const float spacing = 10.0f;
    const float checkbox_y =
        row_top + (btn_h - ImGui::GetFrameHeight()) * 0.5f;

    // Far Left: Exit (Pattern B split footer)
    const char *exit_label = ICON_FA_POWER_OFF " Exit";
    const float exit_w = calcToolbarButtonWidth(exit_label, style, 96.0f);
    ImGui::SetCursorPos(ImVec2(0.0f, row_top));
    if (ImGui::Button(exit_label, ImVec2(exit_w, btn_h))) {
      pending_result_.action = Action::Exit;
    }
    Utils::SetTooltipOnHover("Close Tibia Map Editor");

    // Measure right cluster: [Auto-Match] [ ] Force Load [Load Map]
    const bool show_auto_match = manual_client_override_ && selected_map_info_.valid;
    const char *auto_match_label = ICON_FA_WAND_MAGIC_SPARKLES " Auto-Match";
    const float auto_match_w = show_auto_match ? calcToolbarButtonWidth(auto_match_label, style, 126.0f) : 0.0f;
    const char *force_label = "Force Load";
    const float force_load_w = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(force_label).x;
    const char *load_label = ICON_FA_FOLDER_OPEN " Load Map";
    const float load_w = calcToolbarButtonWidth(load_label, style, 128.0f);
    const float right_width = (show_auto_match ? (auto_match_w + spacing) : 0.0f) + force_load_w + spacing + load_w;
    const float status_x = exit_w + 14.0f;
    const float right_x = std::max(status_x + 80.0f, footer_w - right_width);
    const float status_w = std::max(60.0f, right_x - status_x - 12.0f);

    // Determine status icon, color, and message
    const char *status_icon = ICON_FA_CIRCLE_INFO;
    ImVec4 badge_col = SC::MutedText();
    std::string badge_text = status_message_;
    if (badge_text.empty()) {
      if (selected_map_missing_) {
        status_icon = ICON_FA_CIRCLE_XMARK;
        badge_text = "Selected map file is missing on disk";
        badge_col = SC::DangerText();
      } else if (!selected_map_info_.valid) {
        if (!selected_map_info_.description.empty()) {
          status_icon = ICON_FA_CIRCLE_XMARK;
          badge_text = selected_map_info_.description;
          badge_col = SC::DangerText();
        } else {
          status_icon = ICON_FA_CIRCLE_INFO;
          badge_text = "Select a map to inspect compatibility";
          badge_col = SC::MutedText();
        }
      } else if (client_not_configured_) {
        status_icon = ICON_FA_CIRCLE_XMARK;
        badge_text = "Client not configured (open Client Config)";
        badge_col = SC::DangerText();
      } else if (ignore_signatures_) {
        status_icon = ICON_FA_TRIANGLE_EXCLAMATION;
        badge_text = "Mismatch ignored (Force Load enabled)";
        badge_col = SC::WarningText();
      } else if (signature_mismatch_) {
        status_icon = ICON_FA_TRIANGLE_EXCLAMATION;
        badge_text = "Items version mismatch - enable Force Load";
        badge_col = SC::WarningText();
      } else if (load_enabled_) {
        status_icon = ICON_FA_CIRCLE_CHECK;
        badge_text = "Client matches map items version. Ready to load.";
        badge_col = SC::SuccessText();
      }
    } else if (selected_map_missing_ || !selected_map_info_.valid ||
               client_not_configured_) {
      status_icon = ICON_FA_CIRCLE_XMARK;
      badge_col = SC::DangerText();
    } else if (signature_mismatch_ || ignore_signatures_) {
      status_icon = ICON_FA_TRIANGLE_EXCLAMATION;
      badge_col = SC::WarningText();
    } else if (load_enabled_) {
      status_icon = ICON_FA_CIRCLE_CHECK;
      badge_col = SC::SuccessText();
    }

    ImGui::SetCursorPos(ImVec2(status_x, row_top));
    if (ImGui::BeginChild("##FooterStatus", ImVec2(status_w, btn_h), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
      const float icon_w = ImGui::CalcTextSize(status_icon).x + 6.0f;
      const std::string display_msg = ellipsizeTextToWidth(badge_text, std::max(24.0f, status_w - icon_w), false);
      const bool truncated = (display_msg != badge_text);
      ImGui::SetCursorPosY((btn_h - ImGui::GetTextLineHeight()) * 0.5f);
      ImGui::PushStyleColor(ImGuiCol_Text, badge_col);
      ImGui::TextUnformatted(status_icon);
      ImGui::SameLine(0.0f, 6.0f);
      ImGui::TextUnformatted(display_msg.data(), display_msg.data() + display_msg.size());
      ImGui::PopStyleColor();
      if (!signature_mismatch_message_.empty() || truncated) {
        Utils::SetTooltipOnHover(!signature_mismatch_message_.empty()
                                     ? std::string_view(signature_mismatch_message_)
                                     : std::string_view(badge_text));
      }
    }
    ImGui::EndChild();

    // Right cluster: secondary controls -> primary CTA on far right
    float cursor_x = right_x;
    if (show_auto_match) {
      ImGui::SetCursorPos(ImVec2(cursor_x, row_top));
      if (ImGui::Button(auto_match_label, ImVec2(auto_match_w, btn_h))) {
        pending_result_.action = Action::AutoMatchClient;
      }
      Utils::SetTooltipOnHover(
          "Resume automatic client matching for the selected map");
      cursor_x += auto_match_w + spacing;
    }

    ImGui::SetCursorPos(ImVec2(cursor_x, checkbox_y));
    ImGui::BeginDisabled(!signature_mismatch_);
    ImGui::Checkbox(force_label, &ignore_signatures_);
    ImGui::EndDisabled();
    Utils::SetTooltipOnHover(
        signature_mismatch_
            ? "Bypass client/map items version check and force load"
            : "Only available when client does not match map items version",
        ImGuiHoveredFlags_AllowWhenDisabled);
    cursor_x += force_load_w + spacing;

    ImGui::SetCursorPos(ImVec2(cursor_x, row_top));
    const bool can_load = canLoadNow();
    ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
    ImGui::BeginDisabled(!can_load);
    if (ImGui::Button(load_label, ImVec2(load_w, btn_h)) && can_load) {
      pending_result_.action = Action::LoadMap;
    }
    ImGui::EndDisabled();
    ImGui::PopStyleColor(4);
    if (!can_load) {
      Utils::SetTooltipOnHover(badge_text, ImGuiHoveredFlags_AllowWhenDisabled);
    } else {
      Utils::SetTooltipOnHover("Open the selected map with the active client");
    }
  }
  ImGui::EndChild();

  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
}

} // namespace UI
} // namespace MapEditor
