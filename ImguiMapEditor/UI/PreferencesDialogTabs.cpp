// Prevent GLFW from including OpenGL headers (glad provides them)
#define GLFW_INCLUDE_NONE
#include "PreferencesDialog.h"
#include "../Utils/StringCopy.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "../ext/imhotkey/imHotKey.h"
#include "Presentation/NotificationHelper.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/OtbmSettings.h"
#include "Services/SecondaryClientData.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <glad/glad.h>
#include <imgui.h>
#include <iterator>
#include <nfd.hpp>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;
bool saveHotkeysToFile(const Domain::HotkeyBindingMap& bindings);

void PreferencesDialog::renderTypographySection() {
  if (!ImGui::CollapsingHeader(ICON_FA_FONT " Typography",
                               ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }

  ImGui::Spacing();
  ImGui::TextUnformatted("UI Font Size (Verdana)");

  const int min_pt = static_cast<int>(Typography::MIN_BASE_SIZE);
  const int max_pt = static_cast<int>(Typography::MAX_BASE_SIZE);
  const int default_pt = static_cast<int>(Typography::DEFAULT_BASE_SIZE);
  const float current_size =
      app_settings_ ? app_settings_->getUiFontSize() : Typography::getBaseSize();
  int font_pt = std::clamp(static_cast<int>(std::lround(current_size)),
                           min_pt, max_pt);

  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::SliderInt("##UiFontSize", &font_pt, min_pt, max_pt, "%d pt")) {
    const float next_size = static_cast<float>(font_pt);
    if (app_settings_) {
      app_settings_->setUiFontSize(next_size);
    }
    Typography::setBaseSize(next_size);
  }
  if (ImGui::IsItemDeactivatedAfterEdit() && on_apply_settings_) {
    on_apply_settings_();
  }

  ImGui::SameLine();
  ImGui::BeginDisabled(font_pt == default_pt);
  if (ImGui::Button(ICON_FA_ROTATE_LEFT " Reset##UiFontSizeReset")) {
    if (app_settings_) {
      app_settings_->setUiFontSize(Typography::DEFAULT_BASE_SIZE);
    }
    Typography::setBaseSize(Typography::DEFAULT_BASE_SIZE);
    if (on_apply_settings_) {
      on_apply_settings_();
    }
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Reset UI font size to default (%d pt)", default_pt);
  }

  const int small_pt = static_cast<int>(
      std::lround(Typography::getSize(Typography::Role::Small)));
  const int body_pt = static_cast<int>(
      std::lround(Typography::getSize(Typography::Role::Body)));
  const int title_pt = static_cast<int>(
      std::lround(Typography::getSize(Typography::Role::Title)));

  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextColored(SC::MutedText(),
                       "Verdana | Small %d pt | Default %d pt | Title %d pt",
                       small_pt, body_pt, title_pt);
  }

  ImGui::Spacing();
  if (ImGui::BeginChild("##TypographyPreview", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextColored(SC::MutedText(),
                         "Small (%d pt) - secondary metadata and hints",
                         small_pt);
    }
    ImGui::Text("Default (%d pt) - body text, menus, buttons, inputs, tables",
                body_pt);
    {
      Typography::ScopedFont title_font(Typography::Role::Title);
      ImGui::TextColored(SC::HeaderText(),
                         "Title (%d pt) - primary headings",
                         title_pt);
    }
  }
  ImGui::EndChild();
  ImGui::Spacing();
}

void PreferencesDialog::renderHotkeysTab() {
  ImGui::Spacing();

  if (!hotkey_registry_) {
    ImGui::TextDisabled("Hotkey registry not available.");
    return;
  }

  ImGui::TextWrapped("Configure keyboard shortcuts. Click an action, then use "
                     "the keyboard editor to assign new keys.");

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  // Static storage for editable hotkeys
  static std::vector<ImHotKey::HotKey> hotkeys;
  static std::vector<std::string> names;
  static std::vector<std::string> descriptions;
  static bool initialized = false;

  // Reload from registry when needed
  auto reloadFromRegistry = [&]() {
    hotkeys.clear();
    names.clear();
    descriptions.clear();

    const auto &bindings = hotkey_registry_->getAllBindings();
    // Reserve to avoid reallocations which would invalidate c_str() pointers
    names.reserve(bindings.size());
    descriptions.reserve(bindings.size());
    hotkeys.reserve(bindings.size());

    for (const auto &[action_id, binding] : bindings) {
      names.push_back(action_id);
      descriptions.push_back(binding.category);

      ImHotKey::HotKey hk;
      hk.functionName = names.back().c_str();
      hk.functionLib = descriptions.back().c_str();
      hk.key = binding.key;
      hk.mods = binding.mods;
      hk.isMouse = binding.is_mouse;
      hotkeys.push_back(hk);
    }
    initialized = true;
  };

  if (!initialized || hotkeys.empty()) {
    reloadFromRegistry();
  }

  if (hotkeys.empty()) {
    ImGui::Text("No hotkeys configured.");
    return;
  }

  // Button to open keyboard editor
  if (ImGui::Button(ICON_FA_KEYBOARD " Open Keyboard Editor", ImVec2(-1, 35))) {
    ImGui::OpenPopup("HotKeys Editor");
  }

  // Render the imHotKey editor and handle results
  int appliedIndex = -1;
  ImHotKey::EditResult result = ImHotKey::Edit(hotkeys.data(), hotkeys.size(),
                                               "HotKeys Editor", &appliedIndex);

  // When Apply is clicked, sync immediately
  if (result == ImHotKey::EditResult::Applied && appliedIndex >= 0) {
    // Update registry with the changed binding
    Domain::HotkeyBinding binding;
    binding.action_id = hotkeys[appliedIndex].functionName;
    binding.key = hotkeys[appliedIndex].key;
    binding.mods = hotkeys[appliedIndex].mods;
    binding.category = hotkeys[appliedIndex].functionLib;
    binding.is_mouse = hotkeys[appliedIndex].isMouse;
    hotkey_registry_->registerBinding(binding);

    if (saveHotkeysToFile(hotkey_registry_->getAllBindings())) {
      // Show toast notification
      char shortcut[64];
      ImHotKey::GetHotKeyLib(hotkeys[appliedIndex], shortcut, sizeof(shortcut));
      Presentation::showSuccess(std::string("Set ") +
                                    hotkeys[appliedIndex].functionName + " to " +
                                    shortcut,
                                2000);
    } else {
      Presentation::showError("Failed to save hotkeys to file", 3000);
    }
  }

  ImGui::Spacing();

  // Show current hotkeys - table fills remaining space (minus button height)
  float availHeight =
      ImGui::GetContentRegionAvail().y - 80.0f; // Leave space for button
  if (availHeight > 80.0f) { // Only show if there's enough space
    if (ImGui::BeginChild("HotkeysTableContainer", ImVec2(0, availHeight),
                          true)) {
      if (ImGui::BeginTable("HotkeysTable", 3,
                            ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed,
                                150);
        ImGui::TableSetupColumn("Shortcut", ImGuiTableColumnFlags_WidthFixed,
                                100);
        ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();

        for (size_t i = 0; i < hotkeys.size(); i++) {
          ImGui::TableNextRow();
          ImGui::TableNextColumn();
          ImGui::Text("%s", hotkeys[i].functionName);

          ImGui::TableNextColumn();
          char shortcut[64];
          ImHotKey::GetHotKeyLib(hotkeys[i], shortcut, sizeof(shortcut));
          ImGui::TextColored(SC::INFO, "%s",
                             shortcut[0] ? shortcut : "(none)");

          ImGui::TableNextColumn();
          ImGui::TextDisabled("%s", hotkeys[i].functionLib);
        }
        ImGui::EndTable();
      }
    }
    ImGui::EndChild();
  }

  ImGui::Spacing();

  // Reset button
  if (ImGui::Button(ICON_FA_ROTATE_LEFT " Reset All to Defaults",
                    ImVec2(-1, 30))) {
    *hotkey_registry_ = Services::HotkeyRegistry::createDefaults();
    reloadFromRegistry();

    if (saveHotkeysToFile(hotkey_registry_->getAllBindings())) {
      Presentation::showSuccess("Hotkeys reset to defaults", 2000);
    } else {
      Presentation::showError("Failed to save hotkeys to file", 3000);
    }
  }
}

// ========== OTBM Tab ==========

namespace {
const char* kOtbmTypeNames[] = { "Waypoints", "Spawns", "Houses", "Towns", "Zones", "Save Options" };
const char* kOtbmTypeDescs[] = {
    "Read source and write target for waypoint data",
    "Coming soon",
    "Coming soon",
    "Coming soon",
    "Coming soon",
    "OTBM binary header and format options"
};
const char* kOtbmReadSourceItems[] = { "OTBM", "XML" };
const char* kOtbmReadSourceIcons[] = { ICON_FA_FLOPPY_DISK " ", ICON_FA_FILE " " };
const char* kOtbmWriteTargetItems[] = { "OTBM", "XML", "Both" };
const char* kOtbmWriteTargetIcons[] = { ICON_FA_FLOPPY_DISK " ", ICON_FA_FILE " ", ICON_FA_COPY " " };
} // namespace

void PreferencesDialog::renderOtbmTab() {
  if (!otbm_settings_) {
    ImGui::TextDisabled("OTBM settings are not available.");
    return;
  }
  otbm_tab_active_ = true;
  auto& style = ImGui::GetStyle();
  bool settings_disabled = !otbm_destructive_ack_;

  // ---- Warning Banner ----
  {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 10));
    ImGui::BeginChild("##otbm_warning", ImVec2(0, 0),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_Text]);
    ImGui::Text("%s  Changing OTBM read/write settings can be destructive.",
                 ICON_FA_TRIANGLE_EXCLAMATION);
    ImGui::PopStyleColor();
    ImGui::Spacing();
    ImGui::TextDisabled("Switching formats may cause data to be cleared "
                        "from the previous format on save.");
    ImGui::EndChild();
    ImGui::PopStyleVar();
  }

  ImGui::Spacing();
  ImGui::Checkbox("I understand - enable OTBM preferences", &otbm_destructive_ack_);
  ImGui::Spacing();
  ImGui::Spacing();

  // ---- Main Two-Panel Layout ----
  float category_list_width = 160.0f;
  float footer_height = 52.0f;
  float child_height = ImGui::GetContentRegionAvail().y - footer_height;

  // Left: category list
  {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 6));
    ImGui::BeginGroup();
    if (ImGui::BeginChild("##otbm_type_list", ImVec2(category_list_width, child_height),
                          ImGuiChildFlags_Borders)) {
      ImGui::TextUnformatted("OTBM Categories");
      ImGui::Separator();
      ImGui::Spacing();

      ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 6));
      for (size_t i = 0; i < std::size(kOtbmTypeNames); i++) {
        ImGui::PushID(static_cast<int>(i));
        bool is_selected = (selected_otbm_type_ == static_cast<int>(i));
        if (ImGui::Selectable(kOtbmTypeNames[i], is_selected)) {
          selected_otbm_type_ = static_cast<int>(i);
        }
        ImGui::PopID();
      }
      ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    ImGui::EndGroup();
    ImGui::PopStyleVar();
  }

  ImGui::SameLine();

  // Right: settings panel
  {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 12));
    ImGui::BeginGroup();
    if (ImGui::BeginChild("##otbm_settings_panel", ImVec2(0, child_height),
                          ImGuiChildFlags_Borders)) {
      if (settings_disabled) {
        ImGui::BeginDisabled();
      }

      ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_Text]);
      ImGui::TextUnformatted(kOtbmTypeNames[selected_otbm_type_]);
      ImGui::PopStyleColor();
      ImGui::TextDisabled("%s", kOtbmTypeDescs[selected_otbm_type_]);
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      renderOtbmSettingsPanel();

      if (settings_disabled) {
        ImGui::EndDisabled();
      }
    }
    ImGui::EndChild();
    ImGui::EndGroup();
    ImGui::PopStyleVar();
  }

  // ---- Footer (CTA-first: Apply -> Defaults -> Close) ----
  const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
  const char* apply_label = ICON_FA_CHECK " Apply";
  const char* defaults_label = ICON_FA_ROTATE_LEFT " Defaults";
  const char* close_label = ICON_FA_XMARK " Close";
  const float btn_width = std::max(
      96.0f,
      std::max(ImGui::CalcTextSize(apply_label).x,
               std::max(ImGui::CalcTextSize(defaults_label).x,
                        ImGui::CalcTextSize(close_label).x)) +
          pad_x);
  const float btn_area_width = btn_width * 3.0f + style.ItemSpacing.x * 2.0f;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 8));
  ImGui::BeginChild("##otbm_footer", ImVec2(0, 0),
                    ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
  ImGui::PopStyleVar();

  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::MutedText(),
                     "%s  Changes take effect after restart.",
                     ICON_FA_CIRCLE_INFO);
  ImGui::SameLine();
  ImGui::SetCursorPosX(
      ImGui::GetCursorPosX() +
      std::max(0.0f, ImGui::GetContentRegionAvail().x - btn_area_width));

  // Primary CTA first: Apply
  ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  if (ImGui::Button(apply_label, ImVec2(btn_width, 0))) {
    if (on_apply_settings_) {
      on_apply_settings_();
      Presentation::showSuccess("OTBM settings saved", 2000);
    }
  }
  ImGui::PopStyleColor(4);
  ImGui::SameLine();

  // Secondary action: Defaults
  if (ImGui::Button(defaults_label, ImVec2(btn_width, 0))) {
    otbm_settings_->waypoint_read = Domain::OtbmReadSource::Otbm;
    otbm_settings_->waypoint_write = Domain::OtbmWriteTarget::Otbm;
    otbm_settings_->use_otb_magic = false;
    if (on_apply_settings_) {
      on_apply_settings_();
    }
    Presentation::showSuccess("OTBM settings restored to defaults", 2000);
  }
  ImGui::SameLine();

  // Neutral dismissal last: Close
  if (ImGui::Button(close_label, ImVec2(btn_width, 0))) {
    ImGui::CloseCurrentPopup();
    is_open_ = false;
  }

  ImGui::EndChild();
}

void PreferencesDialog::renderOtbmSettingsPanel() {
  if (!otbm_settings_) return;

  float panel_width = ImGui::GetContentRegionAvail().x;
  float combo_width = panel_width * 0.48f;

  auto renderCombo = [](const char* label, int* val, const char* const items[],
                        const char* const icons[], int count) -> bool {
    if (*val < 0 || *val >= count) *val = 0;
    const char* preview = (items[*val]);
    const char* preview_icon = (icons[*val]);
    bool changed = false;
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo(label, std::format("{}{}", preview_icon, preview).c_str())) {
      for (int i = 0; i < count; i++) {
        ImGui::PushID(i);
        bool sel = (*val == i);
        if (ImGui::Selectable(std::format("{}{}", icons[i], items[i]).c_str(), sel)) { *val = i; changed = true; }
        if (sel) ImGui::SetItemDefaultFocus();
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }
    return changed;
  };
  switch (selected_otbm_type_) {
  case 0: { // Waypoints
    ImGui::SetNextItemWidth(combo_width);
    ImGui::TextUnformatted("Read source");
    int read_val = static_cast<int>(otbm_settings_->waypoint_read);
    if (renderCombo("##ws_read", &read_val, kOtbmReadSourceItems, kOtbmReadSourceIcons, 2))
      otbm_settings_->waypoint_read = static_cast<Domain::OtbmReadSource>(read_val);
    ImGui::TextDisabled("Select the format used as source for reading.");
    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    ImGui::TextUnformatted("Write target");
    int write_val = static_cast<int>(otbm_settings_->waypoint_write);
    if (renderCombo("##ws_write", &write_val, kOtbmWriteTargetItems, kOtbmWriteTargetIcons, 3))
      otbm_settings_->waypoint_write = static_cast<Domain::OtbmWriteTarget>(write_val);
    ImGui::TextDisabled("Select OTBM, XML, or Both for writing waypoints.");
    break;
  }
  case 5: { // Save Options
    ImGui::Checkbox("Use legacy zero (OTB) magic header",
                    &otbm_settings_->use_otb_magic);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(
          "When checked, writes 0x00000000 (legacy OTB wildcard magic) "
          "instead of 'OTBM' when saving.");
    }
    ImGui::TextDisabled("Write legacy zero magic (\\0\\0\\0\\0) instead of 'OTBM' when saving.");
    break;
  }
  default:
    ImGui::TextDisabled("No settings available yet.");
    break;
  }
}

} // namespace UI
} // namespace MapEditor
