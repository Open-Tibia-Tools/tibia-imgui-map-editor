#include "StartupDialog.h"
#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "Utils/FormatUtils.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <imgui.h>
#include <nfd.hpp>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void StartupDialog::initialize(Services::ClientVersionRegistry *registry,
                               Services::ConfigService *config) {
  registry_ = registry;
  config_ = config;

  // Initialize standalone dialogs (DRY - no duplicate rendering)
  new_map_dialog_.initialize(registry);
  new_map_dialog_.setOnConfirm([this](const NewMapPanel::State& config) {
    pending_result_.action = Action::NewMapConfirmed;
    pending_result_.new_map_config = config;
  });

  // Wire up extracted panel components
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
  ImGuiIO &io = ImGui::GetIO();

  // Centered modal window with default size 1280x720
  const ImVec2 default_size(1280.0f, 720.0f);
  ImVec2 center = ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(default_size, ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(900, 550),
                                      ImVec2(FLT_MAX, FLT_MAX));

  // Theme-aware styling - dark overlay removed, uses active theme
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 16));

  ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar;

  if (ImGui::Begin("Tibia Map Editor - Startup", nullptr, flags)) {
    ImVec2 window_size = ImGui::GetWindowSize();
    ImVec2 content_region = ImGui::GetContentRegionAvail();

    // ===== HEADER SECTION =====
    renderHeader();

    ImGui::Spacing();
    ImGui::Spacing();

    // ===== MAIN CONTENT AREA =====
    float footer_height = 60.0f;
    float header_offset = 70.0f;
    float main_height = content_region.y - footer_height - header_offset;

    // Layout dimensions
    float sidebar_width = 180.0f;
    float spacing = 12.0f;
    float remaining_width = content_region.x - sidebar_width - spacing;
    float panel_width = (remaining_width - spacing * 3) / 4.0f;

    // ===== LEFT SIDEBAR =====
    ImGui::BeginChild("##Sidebar", ImVec2(sidebar_width, main_height), true);
    renderSidebar();
    ImGui::EndChild();

    ImGui::SameLine(0, spacing);

    // ===== PANEL 1: Recent Maps List =====
    ImGui::BeginChild("##RecentMaps", ImVec2(panel_width, main_height), true);
    renderRecentMapsPanel(recent_maps);
    ImGui::EndChild();

    ImGui::SameLine(0, spacing);

    // ===== PANEL 2: Selected Map Information =====
    ImGui::BeginChild("##MapInfo", ImVec2(panel_width, main_height), true);
    renderSelectedMapPanel();
    ImGui::EndChild();

    ImGui::SameLine(0, spacing);

    // ===== PANEL 3: Client Information =====
    ImGui::BeginChild("##ClientInfo", ImVec2(panel_width, main_height), true);
    renderClientInfoPanel();
    ImGui::EndChild();

    ImGui::SameLine(0, spacing);

    // ===== PANEL 4: Latest Used Clients =====
    ImGui::BeginChild("##RecentClients", ImVec2(panel_width, main_height),
                      true);
    renderRecentClientsPanel(matched_client_index);
    ImGui::EndChild();

    // ===== FOOTER SECTION =====
    ImGui::Spacing();
    renderFooter();
  }
  ImGui::End();

  ImGui::PopStyleVar(4);

  // ===== RENDER MODALS (using standalone dialogs - DRY) =====
  
  // Trigger dialogs if flag is set
  if (show_new_map_modal_) {
    new_map_dialog_.show();
    show_new_map_modal_ = false;
  }
  
  // Render dialogs (handles their own popup modals)
  new_map_dialog_.render();
}

void StartupDialog::renderHeader() {
  // Uniform button size for all buttons in the UI
  const ImVec2 kUniformButtonSize(150.0f, 36.0f);
  const float header_height = 60.0f;

  // Card-style header background (no scrolling)
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_Header));
  ImGui::BeginChild("##HeaderCard", ImVec2(0, header_height), true,
                    ImGuiWindowFlags_NoScrollbar |
                        ImGuiWindowFlags_NoScrollWithMouse);

  // Primary title (Title role: Default + 2 pt)
  {
    Typography::ScopedFont title_font(Typography::Role::Title);
    ImGui::TextColored(SC::HeaderText(), "Tibia Map Editor");
  }
  // Subtitle (Small role: Default - 2 pt)
  {
    Typography::ScopedFont subtitle_font(Typography::Role::Small);
    ImGui::TextColored(
        SC::MutedText(),
        "Welcome! Start a new project or continue where you left off.");
  }

  // Header buttons on the right (Preferences + Client Configuration)
  float button_spacing = 8.0f;
  float total_buttons_width = kUniformButtonSize.x * 2 + button_spacing;
  float right_padding = 8.0f;
  float button_y = (header_height - kUniformButtonSize.y) / 2.0f;

  // Position first button
  ImGui::SameLine(ImGui::GetWindowWidth() - total_buttons_width -
                  right_padding);
  ImGui::SetCursorPosY(button_y);

  if (ImGui::Button(ICON_FA_GEAR " Preferences", kUniformButtonSize)) {
    pending_result_.action = Action::Preferences;
  }

  // Position second button at same Y level
  ImGui::SameLine(0, button_spacing);
  ImGui::SetCursorPosY(button_y);

  if (ImGui::Button(ICON_FA_SLIDERS " Client Config", kUniformButtonSize)) {
    pending_result_.action = Action::ClientConfiguration;
  }

  ImGui::EndChild();
  ImGui::PopStyleColor(); // ChildBg
}

void StartupDialog::renderSidebar() {
  // Uniform button size for all buttons in the UI
  const ImVec2 kUniformButtonSize(150.0f, 36.0f);

  ImGui::Spacing();

  // New Map button (primary action)
  ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  if (ImGui::Button(ICON_FA_FILE " New map", kUniformButtonSize)) {
    pending_result_.action = Action::NewMap;
  }
  ImGui::PopStyleColor(4);

  ImGui::Spacing();
  ImGui::Spacing();

  // Browse Map button
  if (ImGui::Button(ICON_FA_FOLDER_OPEN " Browse Map", kUniformButtonSize)) {
    pending_result_.action = Action::BrowseMap;
  }

  ImGui::Spacing();
  ImGui::Spacing();

  // Browse .sec MAP button
  if (ImGui::Button(ICON_FA_MAGNIFYING_GLASS " Browse .sec",
                    kUniformButtonSize)) {
    pending_result_.action = Action::BrowseSecMap;
  }
}

void StartupDialog::renderRecentMapsPanel(
    const std::vector<RecentMapEntry> &entries) {
  // Sync state to panel
  recent_maps_panel_.setSelectedIndex(selected_recent_index_);
  recent_maps_panel_.setLoadEnabled(canLoadNow());

  // Delegate rendering to extracted component
  recent_maps_panel_.render(entries);

  // Sync state back
  selected_recent_index_ = recent_maps_panel_.getSelectedIndex();
}

void StartupDialog::renderSelectedMapPanel() {
  // Sync state and delegate to extracted component
  selected_map_panel_.setMapInfo(selected_map_info_);
  selected_map_panel_.render();
}

void StartupDialog::renderClientInfoPanel() {
  // Sync state and delegate to extracted component
  client_info_panel_.setClientInfo(client_info_);
  client_info_panel_.setMapInfo(selected_map_info_);
  client_info_panel_.setSignatureMismatch(signature_mismatch_,
                                          signature_mismatch_message_);
  client_info_panel_.setClientNotConfigured(client_not_configured_);
  client_info_panel_.render();
}

void StartupDialog::renderRecentClientsPanel(
    uint32_t selected_client_index) {
  available_clients_panel_.setSelectedIndex(selected_client_index);
  available_clients_panel_.setSelectedMapInfo(selected_map_info_);
  available_clients_panel_.render();
}

void StartupDialog::renderFooter() {
  const ImVec2 region = ImGui::GetContentRegionAvail();
  const ImGuiStyle &style = ImGui::GetStyle();
  const ImVec2 kLoadBtnSize(130.0f, 36.0f);
  const float footer_height = 50.0f;

  ImGui::BeginChild("##Footer", ImVec2(0, footer_height), false,
                    ImGuiWindowFlags_NoScrollbar);

  const float button_y = (footer_height - kLoadBtnSize.y) * 0.5f;
  const float text_y = (footer_height - ImGui::GetTextLineHeight()) * 0.5f;
  const float checkbox_y = (footer_height - ImGui::GetFrameHeight()) * 0.5f;
  const float spacing = 8.0f;
  const float exit_gap = 18.0f;
  const float right_padding = 8.0f;

  // Version label (left)
  ImGui::SetCursorPosY(text_y);
  ImGui::TextColored(SC::MutedText(), "v%s", Config::APP_VERSION);

  // Right-side controls (CTA-first: Load Map -> Auto-Match -> Force Load | Exit)
  const bool show_auto_match = manual_client_override_ && selected_map_info_.valid;
  const float auto_match_w = show_auto_match ? 150.0f : 0.0f;
  const char *force_label = "Force Load";
  const float force_load_w = ImGui::GetFrameHeight() +
                             style.ItemInnerSpacing.x +
                             ImGui::CalcTextSize(force_label).x;
  const char *exit_label = ICON_FA_POWER_OFF " Exit";
  const float exit_w =
      std::max(110.0f, ImGui::CalcTextSize(exit_label).x +
                           style.FramePadding.x * 2.0f + 16.0f);
  const float right_width =
      kLoadBtnSize.x + spacing +
      (show_auto_match ? (auto_match_w + spacing) : 0.0f) + force_load_w +
      exit_gap + exit_w + right_padding;

  // Compatibility / disabled-Load status badge
  ImVec4 badge_col = SC::MutedText();
  std::string badge_text = status_message_;
  if (badge_text.empty()) {
    if (selected_map_missing_) {
      badge_text = "Selected map file is missing on disk";
      badge_col = SC::DangerText();
    } else if (!selected_map_info_.valid) {
      badge_text = !selected_map_info_.description.empty()
                       ? selected_map_info_.description
                       : "Select a map to inspect compatibility";
      badge_col = !selected_map_info_.description.empty() ? SC::DangerText()
                                                          : SC::MutedText();
    } else if (client_not_configured_) {
      badge_text = "Client not configured (open Client Config)";
      badge_col = SC::DangerText();
    } else if (ignore_signatures_) {
      badge_text = "Mismatch ignored (Force Load enabled)";
      badge_col = SC::WarningText();
    } else if (signature_mismatch_) {
      badge_text = "Items mismatch - enable Force Load";
      badge_col = SC::WarningText();
    } else if (load_enabled_) {
      badge_text = "Compatible - ready to load";
      badge_col = SC::SuccessText();
    }
  } else {
    if (selected_map_missing_ || !selected_map_info_.valid || client_not_configured_) {
      badge_col = SC::DangerText();
    } else if (signature_mismatch_ || ignore_signatures_) {
      badge_col = SC::WarningText();
    } else if (load_enabled_) {
      badge_col = SC::SuccessText();
    }
  }

  ImGui::SameLine(0.0f, 12.0f);
  const float status_x = ImGui::GetCursorPosX();
  const float right_x = std::max(status_x + 60.0f, region.x - right_width);
  const float avail_badge = std::max(60.0f, right_x - status_x - 8.0f);
  ImGui::SetCursorPosY(0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  if (ImGui::BeginChild("##FooterStatus", ImVec2(avail_badge, footer_height),
                        false, ImGuiWindowFlags_NoScrollbar)) {
    ImGui::SetCursorPosY(text_y);
    ImGui::TextColored(badge_col, "%s", badge_text.c_str());
    if (ImGui::IsItemHovered()) {
      if (!signature_mismatch_message_.empty()) {
        ImGui::SetTooltip("%s", signature_mismatch_message_.c_str());
      } else if (ImGui::CalcTextSize(badge_text.c_str()).x > avail_badge) {
        ImGui::SetTooltip("%s", badge_text.c_str());
      }
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();

  // Primary CTA first on left of action cluster: Load Map
  ImGui::SameLine(right_x);
  ImGui::SetCursorPosY(button_y);
  const bool can_load = canLoadNow();
  ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  ImGui::BeginDisabled(!can_load);
  if (ImGui::Button(ICON_FA_UPLOAD " Load Map", kLoadBtnSize) && can_load) {
    pending_result_.action = Action::LoadMap;
  }
  ImGui::EndDisabled();
  ImGui::PopStyleColor(4);
  if (!can_load && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s", badge_text.c_str());
  }

  // Secondary action: Auto-Match (when manually overridden)
  if (show_auto_match) {
    ImGui::SameLine(0.0f, spacing);
    ImGui::SetCursorPosY(button_y);
    if (ImGui::Button(ICON_FA_WAND_MAGIC_SPARKLES " Auto-Match",
                      ImVec2(auto_match_w, kLoadBtnSize.y))) {
      pending_result_.action = Action::AutoMatchClient;
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Resume automatic client matching for the selected map");
    }
  }

  // Secondary toggle: Force Load (Ignore Signatures) gated on mismatch
  ImGui::SameLine(0.0f, spacing);
  ImGui::SetCursorPosY(checkbox_y);
  ImGui::BeginDisabled(!signature_mismatch_);
  ImGui::Checkbox(force_label, &ignore_signatures_);
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(
        signature_mismatch_
            ? "Bypass client/map items version check and force load"
            : "Only available when client does not match map items version");
  }

  // Neutral dismissal clearly separated on far right: Exit
  ImGui::SameLine(0.0f, exit_gap);
  ImGui::SetCursorPosY(button_y);
  if (ImGui::Button(exit_label, ImVec2(exit_w, kLoadBtnSize.y))) {
    pending_result_.action = Action::Exit;
  }

  ImGui::EndChild();
}

} // namespace UI
} // namespace MapEditor
