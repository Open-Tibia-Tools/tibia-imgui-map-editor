#include "UI/Dialogs/Import/ImportMapDialog.h"

#include "Core/Config.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Import/ImportDialogHelpers.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/FeedbackBanner.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <imgui.h>
#include <utility>

namespace MapEditor::UI {

namespace {

constexpr const char *kPopupTitle = "Import Map###ImportMapDialog";

constexpr std::array<const char *, 4> kEntityBehaviorLabels{{
    "Smart Merge",
    "Merge",
    "Insert",
    "Don't Import",
}};

constexpr std::array<const char *, 2> kSpawnBehaviorLabels{{
    "Merge",
    "Don't Import",
}};

void renderImportBehaviorCombo(const char *label,
                               Services::ImportBehavior &value,
                               const char *tooltip) {
  int current = std::clamp(static_cast<int>(value), 0,
                           static_cast<int>(kEntityBehaviorLabels.size()) - 1);
  if (ImGui::Combo(label, &current, kEntityBehaviorLabels.data(),
                   static_cast<int>(kEntityBehaviorLabels.size()))) {
    value = static_cast<Services::ImportBehavior>(current);
  }
  Utils::SetTooltipOnHover(tooltip);
}

} // namespace

void ImportMapDialog::show() {
  file_dialog_owner_.cancelPending();
  should_open_ = true;
  is_open_ = true;
  escape_guard_.reset();
  options_ = ImportOptions{};
  path_buffer_.clear();
  last_checked_path_.clear();
  inline_error_.clear();
  source_file_exists_ = false;
}

void ImportMapDialog::close() {
  file_dialog_owner_.cancelPending();
  should_open_ = false;
  is_open_ = false;
  escape_guard_.reset();
}

void ImportMapDialog::setInlineError(std::string error) {
  inline_error_ = std::move(error);
}

void ImportMapDialog::setOptions(const ImportOptions &options) {
  options_ = options;
  options_.offset.x = std::clamp(options_.offset.x, -Config::Map::MAX_SIZE,
                                 Config::Map::MAX_SIZE);
  options_.offset.y = std::clamp(options_.offset.y, -Config::Map::MAX_SIZE,
                                 Config::Map::MAX_SIZE);
  options_.offset.z = static_cast<int16_t>(
      std::clamp<int>(options_.offset.z, -Config::Map::MAX_FLOOR,
                      Config::Map::MAX_FLOOR));
  setSourcePath(options_.source_path);
}

void ImportMapDialog::setSourcePath(const std::filesystem::path &path) {
  path_buffer_ = MapEditor::Utils::fromUtf8Path(path);
  last_checked_path_.clear();
  inline_error_.clear();
  if (path_buffer_.empty()) {
    options_.source_path.clear();
    source_file_exists_ = false;
    return;
  }
  ImportDialogHelpers::updateCachedFilePathValidation({
      .buffer = path_buffer_,
      .last_checked = last_checked_path_,
      .resolved_path = options_.source_path,
      .is_valid_file = source_file_exists_,
  });
}

void ImportMapDialog::renderFileSection(float frame_h) {
  ImGui::TextUnformatted(ICON_FA_FILE " Map File");

  const std::string prev_buffer = path_buffer_;
  ImportDialogHelpers::renderFilePathPickerRow(
      {
          .buffer = path_buffer_,
          .last_checked = last_checked_path_,
          .resolved_path = options_.source_path,
          .is_valid_file = source_file_exists_,
      },
      {
          .input_id = "##path",
          .browse_button_id = ICON_FA_FOLDER_OPEN "##BrowseMapFile",
          .browse_tooltip = "Select .otbm map file",
          .filter_name = "OTBM Files",
          .filter_spec = "otbm",
          .frame_height = frame_h,
          .file_dialog_service = file_dialog_service_,
          .owner_token = file_dialog_owner_.token(),
          .on_async_picked =
              [this](const std::filesystem::path &picked) {
                if (!is_open_) {
                  return;
                }
                path_buffer_ = MapEditor::Utils::fromUtf8Path(picked);
                last_checked_path_.clear();
                inline_error_.clear();
              },
          .on_async_error =
              [this](const std::string &err) {
                if (!is_open_) {
                  return;
                }
                setInlineError(err);
              },
      });
  if (path_buffer_ != prev_buffer) {
    inline_error_.clear();
  }
}

void ImportMapDialog::renderOffsetSection() {
  ImGui::TextUnformatted(ICON_FA_ARROWS_UP_DOWN_LEFT_RIGHT " Import Offset");
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextDisabled(
        "Coordinate delta applied to imported tiles (0, 0, 0 keeps original positions)");
  }

  int offset_x = options_.offset.x;
  int offset_y = options_.offset.y;
  int offset_z = options_.offset.z;

  ImGui::PushItemWidth(110.0f);
  if (ImGui::InputInt("X", &offset_x)) {
    options_.offset.x =
        std::clamp(offset_x, -Config::Map::MAX_SIZE, Config::Map::MAX_SIZE);
  }
  Utils::SetTooltipOnHover("Horizontal X delta (-65535 to 65535)");

  ImGui::SameLine();
  if (ImGui::InputInt("Y", &offset_y)) {
    options_.offset.y =
        std::clamp(offset_y, -Config::Map::MAX_SIZE, Config::Map::MAX_SIZE);
  }
  Utils::SetTooltipOnHover("Vertical Y delta (-65535 to 65535)");

  ImGui::SameLine();
  if (ImGui::InputInt("Z", &offset_z)) {
    options_.offset.z = static_cast<int16_t>(std::clamp<int>(
        offset_z, -static_cast<int>(Config::Map::MAX_FLOOR),
        static_cast<int>(Config::Map::MAX_FLOOR)));
  }
  Utils::SetTooltipOnHover(
      "Floor delta (-15 to 15; 0 keeps original floors, negative shifts up)");
  ImGui::PopItemWidth();
}

void ImportMapDialog::renderMergeModeSection() {
  ImGui::TextUnformatted(ICON_FA_LAYER_GROUP " Merge Mode");
  if (ImGui::RadioButton("Merge with existing tiles",
                         !options_.overwrite_existing)) {
    options_.overwrite_existing = false;
  }
  Utils::SetTooltipOnHover(
      "Keep existing target ground and append imported items, flags, and spawns");

  if (ImGui::RadioButton("Overwrite existing tiles",
                         options_.overwrite_existing)) {
    options_.overwrite_existing = true;
  }
  Utils::SetTooltipOnHover(
      "Replace overlapping target tiles, items, houses, and zones with imported tiles");

  if (options_.overwrite_existing) {
    ImGui::Spacing();
    (void)Widgets::renderFeedbackBanner({
        .severity = Core::UserFeedback::Severity::Warning,
        .message =
            "Existing tiles, stacked items, house assignments, and zones at "
            "overlapping coordinates will be replaced.",
        .title = "Overwrite Mode Enabled",
        .id = "##ImportOverwriteWarning",
    });
  }
}

void ImportMapDialog::renderEntityBehaviourSection() {
  ImGui::TextUnformatted(ICON_FA_SLIDERS " Import Behaviour");

  ImGui::PushItemWidth(220.0f);
  renderImportBehaviorCombo(
      "House Import", options_.house_mode,
      "Smart Merge: reuse matching ID+name+town or remap conflicts. "
      "Merge: reuse by ID. Insert: allocate new IDs. Don't Import: strip houses.");
  renderImportBehaviorCombo(
      "Town Import", options_.town_mode,
      "Smart Merge: reuse matching ID+name or remap conflicts. "
      "Merge: reuse by ID. Insert: allocate new IDs. Don't Import: skip towns.");

  int spawn_idx = std::clamp(static_cast<int>(options_.spawn_mode), 0,
                             static_cast<int>(kSpawnBehaviorLabels.size()) - 1);
  if (ImGui::Combo("Spawn Import", &spawn_idx, kSpawnBehaviorLabels.data(),
                   static_cast<int>(kSpawnBehaviorLabels.size()))) {
    options_.spawn_mode = static_cast<Services::SpawnImportBehavior>(spawn_idx);
  }
  Utils::SetTooltipOnHover(
      "Merge imported spawns and creatures with coordinate shifting, or skip them");
  ImGui::PopItemWidth();

  ImGui::Spacing();
  ImGui::Checkbox("Create safety backup snapshot before importing",
                  &options_.create_backup_snapshot);
  Utils::SetTooltipOnHover(
      "Write a timestamped backup snapshot of the current map before applying imported tiles");
}

ImportMapDialog::Result ImportMapDialog::renderFooter(float /*frame_h*/) {
  const auto action = ImportDialogHelpers::renderImportDialogFooter(
      {
          .primary_label = ICON_FA_FILE_IMPORT " Import",
          .cancel_label = ICON_FA_XMARK " Cancel",
          .primary_tooltip = "Start map import (Enter)",
          .disabled_tooltip = "Select an existing .otbm map file first",
          .cancel_tooltip = "Cancel import (Esc)",
          .can_confirm = !options_.source_path.empty() && source_file_exists_,
          .destructive_primary = false,
      },
      escape_guard_);

  if (action == ImportDialogHelpers::FooterAction::Confirmed) {
    inline_error_.clear();
    return Result::Confirmed;
  }
  if (action == ImportDialogHelpers::FooterAction::Cancelled) {
    file_dialog_owner_.cancelPending();
    is_open_ = false;
    escape_guard_.reset();
    return Result::Cancelled;
  }
  return Result::None;
}

ImportMapDialog::Result ImportMapDialog::render() {
  if (!should_open_ && !is_open_) {
    return Result::None;
  }

  Result result = Result::None;
  const bool focus_on_open = should_open_;
  should_open_ = false;
  is_open_ = true;

  Utils::prepareCenteredDialogWindow(ImVec2(540.0f, 0.0f), focus_on_open,
                                     ImGuiCond_Appearing, ImGuiCond_Appearing);

  constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                      ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoResize;
  bool keep_open = true;
  if (ImGui::Begin(kPopupTitle, &keep_open, kFlags)) {
    const float frame_h = ImGui::GetFrameHeight();

    renderFileSection(frame_h);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    renderOffsetSection();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    renderMergeModeSection();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    renderEntityBehaviourSection();

    if (!inline_error_.empty()) {
      ImGui::Spacing();
      (void)Widgets::renderFeedbackBanner({
          .severity = Core::UserFeedback::Severity::Error,
          .message = inline_error_,
          .title = "Import Failed",
          .id = "##ImportInlineError",
      });
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    result = renderFooter(frame_h);
  }
  ImGui::End();

  if (result == Result::None && is_open_ && !keep_open &&
      !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
    file_dialog_owner_.cancelPending();
    is_open_ = false;
    escape_guard_.reset();
    result = Result::Cancelled;
  }

  return result;
}

} // namespace MapEditor::UI
