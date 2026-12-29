#include "PreferencesDialog.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/HotkeyRegistry.h"
#include "Services/SecondaryClientData.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/HighlightPreferencesSection.h"
#include "UI/Widgets/HotkeyEditorModal.h"
#include "Utils/PathUtf8.h"
#include "Utils/StackFormat.h"
#include "Utils/StringCopy.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
#include <iterator>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

namespace {

struct SlotStyleOption {
  Core::SlotStyle style;
  const char *label;
  const char *active_label;
  const char *description;
  const char *preview_id;
};

constexpr std::array<SlotStyleOption, 2> kSlotStyleOptions = {{
    {Core::SlotStyle::Rounded, "Rounded", "Rounded (Active)",
     "Soft rounded corners with theme-tinted selection", "##SlotPreviewRounded"},
    {Core::SlotStyle::Sunken, "Classic Sunken", "Classic Sunken (Active)",
     "Classic Tibia-style 1px beveled recessed wells", "##SlotPreviewSunken"},
}};

[[nodiscard]] const SlotStyleOption &findSlotStyleOption(Core::SlotStyle style) noexcept {
  for (const auto &opt : kSlotStyleOptions) {
    if (opt.style == style) {
      return opt;
    }
  }
  return kSlotStyleOptions[0];
}

void drawSlotPreviewGlyph(ImDrawList *dl, ImVec2 min_pos, ImVec2 max_pos,
                          const char *glyph, ImU32 color) {
  const ImVec2 sz = ImGui::CalcTextSize(glyph);
  const ImVec2 pos(
      std::floor(min_pos.x + ((max_pos.x - min_pos.x) - sz.x) * 0.5f),
      std::floor(min_pos.y + ((max_pos.y - min_pos.y) - sz.y) * 0.5f));
  dl->AddText(pos, color, glyph);
}

bool renderSlotStylePreviewOption(const SlotStyleOption &opt, bool is_active) {
  constexpr float kSlotSz = 32.0f;
  constexpr float kSlotGap = 4.0f;
  constexpr float kLabelGap = 4.0f;
  constexpr float kSlotsW = kSlotSz * 2.0f + kSlotGap;

  const char *header = is_active ? opt.active_label : opt.label;
  float label_w = 0.0f;
  float label_h = 0.0f;
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    // Size from active_label so toggling styles never shifts sibling preview blocks horizontally.
    const ImVec2 lsz = ImGui::CalcTextSize(opt.active_label);
    label_w = lsz.x;
    label_h = lsz.y;
  }

  const float block_w = std::max(kSlotsW, std::ceil(label_w));
  const float block_h = std::ceil(label_h + kLabelGap + kSlotSz);
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const bool clicked = ImGui::InvisibleButton(opt.preview_id, ImVec2(block_w, block_h));
  const bool hovered = ImGui::IsItemHovered();

  ImDrawList *dl = ImGui::GetWindowDrawList();
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const ImU32 title_col = ImGui::GetColorU32(
        is_active ? SC::InfoText() : (hovered ? SC::HeaderText() : SC::MutedText()));
    dl->AddText(ImVec2(std::floor(origin.x), std::floor(origin.y)),
                title_col, header);
  }

  const float slot_y = std::floor(origin.y + label_h + kLabelGap);
  const ImVec2 s0_min(std::floor(origin.x), slot_y);
  const ImVec2 s0_max(s0_min.x + kSlotSz, s0_min.y + kSlotSz);
  const ImVec2 s1_min(s0_max.x + kSlotGap, slot_y);
  const ImVec2 s1_max(s1_min.x + kSlotSz, s1_min.y + kSlotSz);

  {
    ScopedSlotStyle scoped(opt.style);
    drawSpriteSlotChrome(dl, s0_min, s0_max, {.hovered = hovered});
    drawSpriteSlotChrome(dl, s1_min, s1_max, {.selected = true});
  }

  drawSlotPreviewGlyph(dl, s0_min, s0_max, ICON_FA_CUBE,
                       ImGui::GetColorU32(SC::TextPrimary()));
  drawSlotPreviewGlyph(dl, s1_min, s1_max, ICON_FA_SHIELD,
                       ImGui::GetColorU32(SC::InfoText()));

  std::array<char, 128> tip_buf{};
  Utils::SetTooltipOnHover(MapEditor::Utils::formatToStack(
      tip_buf, "{}: {}", opt.label, opt.description));
  return clicked;
}

} // namespace

void PreferencesDialog::show() {
  should_open_ = true;
  refreshSecondaryPresets();
}

void PreferencesDialog::refreshSecondaryPresets() {
  secondary_presets_.clear();
  selected_secondary_preset_ = -1;
  if (!version_registry_) {
    return;
  }

  const auto data_root = Services::StoragePaths::getBundledDataDir();
  for (const auto *cv : version_registry_->getAllVersions()) {
    if (!cv || cv->getClientPath().empty()) {
      continue;
    }
    SecondaryClientPreset preset;
    preset.index = cv->getIndex();
    preset.folder_path = cv->getClientPath();
    preset.files_valid = cv->validateFiles(data_root);
    const char *badge = preset.files_valid ? "Ready" : "Missing files";
    preset.label = cv->getVersion() > 0
                       ? std::format("{} ({}) [{}]", cv->getName(),
                                     cv->getVersion(), badge)
                       : std::format("{} [{}]", cv->getName(), badge);
    if (secondary_folder_path_[0] != '\0' &&
        preset.folder_path ==
            ::MapEditor::Utils::toUtf8Path(secondary_folder_path_)) {
      selected_secondary_preset_ = static_cast<int>(secondary_presets_.size());
    }
    secondary_presets_.push_back(std::move(preset));
  }
}

PreferencesDialog::Result PreferencesDialog::render() {
  Result result = Result::None;

  if (should_open_) {
    ImGui::OpenPopup("Preferences###PreferencesDialog");
    should_open_ = false;
    is_open_ = true;
  }

  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(640, 500), ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(540, 420),
                                      ImVec2(FLT_MAX, FLT_MAX));

  if (ImGui::BeginPopupModal("Preferences###PreferencesDialog", &is_open_, 0)) {
    const ImGuiStyle &style = ImGui::GetStyle();
    bool opened_client_config = false;

    // Header bar with quick "Manage Clients..." trigger
    {
      ImGui::AlignTextToFramePadding();
      ImGui::TextColored(SC::HeaderText(), ICON_FA_GEAR " Preferences");

      const char *manage_label = ICON_FA_SLIDERS " Manage Clients...";
      const float manage_w =
          ImGui::CalcTextSize(manage_label).x + style.FramePadding.x * 2.0f + 8.0f;
      ImGui::SameLine(std::max(
          0.0f, ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - manage_w));
      ImGui::BeginDisabled(!on_open_client_config_);
      if (ImGui::Button(manage_label, ImVec2(manage_w, 0))) {
        opened_client_config = true;
      }
      ImGui::EndDisabled();
      Utils::SetTooltipOnHover(
          on_open_client_config_
              ? "Open Client Configuration to add, edit, or test client profiles"
              : "Client Configuration is unavailable",
          ImGuiHoveredFlags_AllowWhenDisabled);
      ImGui::Separator();
      ImGui::Spacing();
    }

    const float footer_height =
        ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;

    // Tab bar for active preference categories
    if (ImGui::BeginTabBar("PreferencesTabs")) {
      if (ImGui::BeginTabItem(ICON_FA_PEN " Editor")) {
        const float body_h =
            std::max(100.0f, ImGui::GetContentRegionAvail().y - footer_height);
        if (ImGui::BeginChild("##PrefsEditorBody", ImVec2(0, body_h),
                              ImGuiChildFlags_None)) {
          renderEditorTab();
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem(ICON_FA_KEYBOARD " Hotkeys")) {
        const float body_h =
            std::max(100.0f, ImGui::GetContentRegionAvail().y - footer_height);
        if (ImGui::BeginChild("##PrefsHotkeysBody", ImVec2(0, body_h),
                              ImGuiChildFlags_None)) {
          renderHotkeysTab();
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem(ICON_FA_CLONE " Secondary Client")) {
        const float body_h =
            std::max(100.0f, ImGui::GetContentRegionAvail().y - footer_height);
        if (ImGui::BeginChild("##PrefsSecondaryBody", ImVec2(0, body_h),
                              ImGuiChildFlags_None)) {
          renderSecondaryClientTab();
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }

    // Pinned footer (rendered cleanly below scrollable tab body)
    ImGui::Separator();
    ImGui::Spacing();
    const float button_width = 110.0f;
    ImGui::SetCursorPosX(
        ImGui::GetCursorPosX() +
        std::max(0.0f, (ImGui::GetContentRegionAvail().x - button_width) * 0.5f));
    if (ImGui::Button(ICON_FA_CHECK " Close", ImVec2(button_width, 0))) {
      file_dialog_owner_.cancelPending();
      result = Result::Closed;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }

    if (opened_client_config) {
      file_dialog_owner_.cancelPending();
      result = Result::Closed;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    } else if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
               !ImGui::IsAnyItemActive() &&
               !ImGui::IsPopupOpen(HotkeyEditorModal::kPopupTitle) &&
               ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      file_dialog_owner_.cancelPending();
      result = Result::Closed;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }

    ImGui::EndPopup();

    if (opened_client_config && on_open_client_config_) {
      on_open_client_config_();
    }
  } else if (is_open_) {
    file_dialog_owner_.cancelPending();
    is_open_ = false;
    result = Result::Closed;
  }

  return result;
}

void PreferencesDialog::renderEditorTab() {
  ImGui::Spacing();

  // === Theme & Appearance ===
  if (ImGui::CollapsingHeader(ICON_FA_PALETTE " Theme & Appearance",
                              ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Spacing();

    float combo_width = 220.0f;
    ImGui::TextUnformatted("Select Theme");

    const char *current_name = theme_ptr_ ? GetThemeName(*theme_ptr_) : "Select Theme";
    ImGui::SetNextItemWidth(combo_width);
    if (ImGui::BeginCombo("##ThemeCombo", current_name)) {
      for (const auto &theme : AVAILABLE_THEMES) {
        ImGui::PushID(static_cast<int>(theme.type));
        bool is_selected = theme_ptr_ && (*theme_ptr_ == theme.type);
        const char *theme_icon =
            (theme.type == ThemeType::DocumentDark || theme.type == ThemeType::DocumentMidnight)
                ? ICON_FA_MOON
                : (theme.type == ThemeType::DocumentLight ? ICON_FA_SUN : ICON_FA_CIRCLE);
        ImGui::PushStyleColor(ImGuiCol_Text, theme.preview_color);
        ImGui::TextUnformatted(ICON_FA_SQUARE);
        ImGui::PopStyleColor();
        ImGui::SameLine();
        std::array<char, 96> label_buf{};
        const auto label =
            MapEditor::Utils::formatToStack(label_buf, "{} {}", theme_icon, theme.name);
        if (ImGui::Selectable(label.data(), is_selected)) {
          ApplyTheme(theme.type);
          if (theme_ptr_) *theme_ptr_ = theme.type;
          if (on_apply_settings_) on_apply_settings_();
        }
        if (theme.description) {
          Utils::SetTooltipOnHover(theme.description);
        }
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }

    auto renderComboDescription = [](const char *desc) {
      if (!desc || desc[0] == '\0') {
        return;
      }
      ImGui::SameLine();
      ImGui::BeginGroup();
      ImGui::AlignTextToFramePadding();
      ImGui::PushTextWrapPos(0.0f);
      ImGui::TextColored(SC::MutedText(), "%s", desc);
      ImGui::PopTextWrapPos();
      ImGui::EndGroup();
    };

    if (theme_ptr_) {
      auto it = std::ranges::find_if(AVAILABLE_THEMES, [this](const ThemeInfo &ti) {
        return ti.type == *theme_ptr_;
      });
      if (it != std::end(AVAILABLE_THEMES)) {
        renderComboDescription(it->description);
      }
    }

    if (app_settings_) {
      ImGui::Spacing();
      ImGui::TextUnformatted("Tile / Slot Style");

      const SlotStyleOption &active_opt = findSlotStyleOption(app_settings_->slotStyle);
      ImGui::SetNextItemWidth(combo_width);
      if (ImGui::BeginCombo("##SlotStyleCombo", active_opt.label)) {
        for (const auto &opt : kSlotStyleOptions) {
          ImGui::PushID(static_cast<int>(opt.style));
          const bool is_sel = (app_settings_->slotStyle == opt.style);
          if (ImGui::Selectable(opt.label, is_sel)) {
            app_settings_->slotStyle = opt.style;
            setActiveSlotStyle(opt.style);
            if (on_apply_settings_) {
              on_apply_settings_();
            }
          }
          Utils::SetTooltipOnHover(opt.description);
          ImGui::PopID();
        }
        ImGui::EndCombo();
      }

      renderComboDescription(findSlotStyleOption(app_settings_->slotStyle).description);

      ImGui::Spacing();
      if (ImGui::BeginChild("##SlotStylePreview", ImVec2(0.0f, 0.0f),
                            ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
        for (size_t i = 0; i < kSlotStyleOptions.size(); ++i) {
          if (i > 0) {
            ImGui::SameLine(0.0f, 24.0f);
          }
          const auto &opt = kSlotStyleOptions[i];
          if (renderSlotStylePreviewOption(opt, app_settings_->slotStyle == opt.style)) {
            if (app_settings_->slotStyle != opt.style) {
              app_settings_->slotStyle = opt.style;
              setActiveSlotStyle(opt.style);
              if (on_apply_settings_) {
                on_apply_settings_();
              }
            }
          }
        }
      }
      ImGui::EndChild();
    }

    ImGui::Spacing();
  }

  if (app_settings_ &&
      Widgets::renderHighlightPreferencesSection(app_settings_->highlight)) {
    if (on_apply_settings_) {
      on_apply_settings_();
    }
  }

  renderTypographySection();
  renderBrushesSection();
  renderSelectionSection();
  renderPropertiesSection();
  renderPaletteTooltipSection();

  if (view_settings_ && ImGui::CollapsingHeader(ICON_FA_MAP " Minimap",
                                                ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Spacing();
    int delay = std::clamp(view_settings_->minimap_update_delay_ms, 50, 5000);
    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::SliderInt("Minimap Update Delay", &delay, 50, 5000, "%d ms")) {
      view_settings_->minimap_update_delay_ms = delay;
    }
    if (ImGui::IsItemDeactivatedAfterEdit() && on_apply_settings_) on_apply_settings_();
    Utils::SetTooltipOnHover(
        "Debounce interval for refreshing dirty minimap chunks while editing.");
    ImGui::Spacing();
  }

  renderIngamePreviewSection();
}

void PreferencesDialog::renderSecondaryClientTab() {
  ImGui::Spacing();

  // Description
  ImGui::TextWrapped(
      "Load a secondary client to visualize items missing from your primary "
      "client. Items from the secondary client will render with a red tint.");

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  // Check if secondary client is already loaded
  auto *sec_client = secondary_client_.get();
  bool is_loaded = sec_client && sec_client->isLoaded();

  if (is_loaded) {
    bool is_active = sec_client->isActive();

    if (is_active) {
      ImGui::TextColored(SC::SuccessText(),
                         ICON_FA_CHECK " Secondary Client Active");
    } else {
      ImGui::TextColored(SC::WarningText(),
                         ICON_FA_PAUSE " Secondary Client Loaded (Inactive)");
    }

    ImGui::Spacing();

    // Wrap long folder paths safely
    ImGui::TextWrapped(
        "Folder: %s",
        ::MapEditor::Utils::fromUtf8Path(sec_client->getFolderPath()).c_str());
    ImGui::Text("Version: %u.%02u", sec_client->getClientVersion() / 100,
                sec_client->getClientVersion() % 100);
    ImGui::Text("Items: %zu", sec_client->getItemCount());

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Activate/Deactivate toggle
    bool active = is_active;
    if (ImGui::Checkbox("Active", &active)) {
      if (on_toggle_secondary_) {
        on_toggle_secondary_(active);
      }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(When inactive, missing items show as placeholders)");

    ImGui::Spacing();

    // Visual settings (only when active)
    if (is_active) {
      ImGui::TextUnformatted("Visual Settings:");

      float tint = sec_client->getTintIntensity();
      ImGui::SetNextItemWidth(200);
      if (ImGui::SliderFloat("Tint Intensity", &tint, 0.0f, 1.0f, "%.2f")) {
        sec_client->setTintIntensity(tint);
      }
      ImGui::SameLine();
      ImGui::TextDisabled("(Red overlay strength)");

      float alpha = sec_client->getAlphaMultiplier();
      ImGui::SetNextItemWidth(200);
      if (ImGui::SliderFloat("Opacity", &alpha, 0.3f, 1.0f, "%.2f")) {
        sec_client->setAlphaMultiplier(alpha);
      }
      ImGui::SameLine();
      ImGui::TextDisabled("(Item transparency)");

      ImGui::Spacing();
    }

    // Unload button
    if (ImGui::Button(ICON_FA_TRASH " Unload Secondary Client",
                      ImVec2(-1, 30))) {
      if (on_unload_secondary_) {
        on_unload_secondary_();
        secondary_error_.clear();
      }
    }
  } else {
    // Configured client selector alongside Custom Folder...
    if (!secondary_presets_.empty()) {
      ImGui::TextUnformatted("Configured Client Profile:");
      const char *combo_preview =
          (selected_secondary_preset_ >= 0 &&
           selected_secondary_preset_ <
               static_cast<int>(secondary_presets_.size()))
              ? secondary_presets_[selected_secondary_preset_].label.c_str()
              : "Custom Folder...";

      ImGui::SetNextItemWidth(-1.0f);
      if (ImGui::BeginCombo("##SecondaryClientPreset", combo_preview)) {
        for (size_t i = 0; i < secondary_presets_.size(); ++i) {
          ImGui::PushID(static_cast<int>(secondary_presets_[i].index));
          const bool is_sel =
              (selected_secondary_preset_ == static_cast<int>(i));
          const ImVec4 item_col = secondary_presets_[i].files_valid
                                      ? SC::SuccessText()
                                      : SC::WarningText();
          ImGui::PushStyleColor(ImGuiCol_Text, item_col);
          if (ImGui::Selectable(secondary_presets_[i].label.c_str(), is_sel)) {
            selected_secondary_preset_ = static_cast<int>(i);
            ::MapEditor::Utils::copyTruncate(
                secondary_folder_path_,
                ::MapEditor::Utils::fromUtf8Path(
                    secondary_presets_[i].folder_path));
            secondary_error_.clear();
          }
          ImGui::PopStyleColor();
          ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::Selectable("Custom Folder...",
                              selected_secondary_preset_ < 0)) {
          selected_secondary_preset_ = -1;
        }
        ImGui::EndCombo();
      }
      ImGui::Spacing();
    }

    // Input field for folder
    ImGui::TextWrapped(
        "Client Folder (containing Tibia.dat/Tibia.spr or Protobuf assets):");
    const float browse_w = ImGui::GetFrameHeight() + 12.0f;
    ImGui::SetNextItemWidth(
        std::max(120.0f, ImGui::GetContentRegionAvail().x - browse_w -
                             ImGui::GetStyle().ItemSpacing.x));
    if (ImGui::InputText("##FolderPath", secondary_folder_path_,
                         sizeof(secondary_folder_path_))) {
      selected_secondary_preset_ = -1;
    }
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_FOLDER_OPEN "##BrowseFolder",
                      ImVec2(browse_w, 0)) &&
        file_dialog_service_) {
      Core::OpenFolderDialogOptions opts;
      if (secondary_folder_path_[0] != '\0') {
        opts.default_directory =
            ::MapEditor::Utils::toUtf8Path(secondary_folder_path_);
      }
      file_dialog_service_->showOpenFolderDialog(
          opts, file_dialog_owner_.token(),
          [this](const Core::FileDialogResult &res) {
            if (!res.isSelected() || !is_open_) {
              return;
            }
            ::MapEditor::Utils::copyTruncate(
                secondary_folder_path_,
                ::MapEditor::Utils::fromUtf8Path(res.firstPath()));
            selected_secondary_preset_ = -1;
            secondary_error_.clear();
          });
    }
    Utils::SetTooltipOnHover("Browse for custom client folder");

    ImGui::TextWrapped(
        "Client version will be auto-detected from client files/signatures.");

    ImGui::Spacing();

    // Error display (wrapped for long paths/messages)
    if (!secondary_error_.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, SC::DangerText());
      ImGui::TextWrapped(ICON_FA_TRIANGLE_EXCLAMATION " %s",
                         secondary_error_.c_str());
      ImGui::PopStyleColor();
      ImGui::Spacing();
    }

    // Load button (Primary CTA)
    const bool can_load = secondary_folder_path_[0] != '\0';
    ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
    ImGui::BeginDisabled(!can_load);
    if (ImGui::Button(ICON_FA_DOWNLOAD " Load Secondary Client",
                      ImVec2(-1, 30))) {
      if (on_load_secondary_) {
        secondary_error_.clear();
        bool success = on_load_secondary_(
            ::MapEditor::Utils::toUtf8Path(secondary_folder_path_));

        if (!success) {
          secondary_error_ =
              "Failed to load secondary client. Verify the folder contains valid "
              "client assets (Tibia.dat/Tibia.spr or assets/catalog-content.json).";
        }
      }
    }
    ImGui::EndDisabled();
    ImGui::PopStyleColor(4);
    if (!can_load) {
      Utils::SetTooltipOnHover(
          "Select a configured client or enter a client folder path first",
          ImGuiHoveredFlags_AllowWhenDisabled);
    }
  }
}

} // namespace UI
} // namespace MapEditor
