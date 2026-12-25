#include "ImportMonstersDialog.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <system_error>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <nfd.hpp>

#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI {

namespace SC = SemanticColors;

namespace {

constexpr const char *kPopupTitle = "Import Monsters/NPC###ImportMonstersDialog";

} // namespace

void ImportMonstersDialog::show() {
  should_open_ = true;
  options_ = ImportOptions{};
  path_buffer_.clear();
  last_checked_path_.clear();
  source_file_exists_ = false;
}

void ImportMonstersDialog::updateSourcePathValidation() {
  if (path_buffer_ == last_checked_path_) {
    return;
  }
  last_checked_path_ = path_buffer_;
  options_.source_path = MapEditor::Utils::toUtf8Path(path_buffer_);
  if (options_.source_path.empty()) {
    source_file_exists_ = false;
    return;
  }
  std::error_code ec;
  source_file_exists_ =
      std::filesystem::exists(options_.source_path, ec) &&
      std::filesystem::is_regular_file(options_.source_path, ec) && !ec;
}

void ImportMonstersDialog::renderFileSection(float frame_h) {
  const ImGuiStyle &style = ImGui::GetStyle();

  ImGui::TextUnformatted(ICON_FA_FILE " Spawns File");
  ImGui::TextDisabled(
      "Select a spawns.xml, monster.xml, or npc.xml file to import");

  ImGui::SetNextItemWidth(std::max(
      120.0f,
      ImGui::GetContentRegionAvail().x - frame_h - style.ItemSpacing.x));
  ImGui::InputText("##path", &path_buffer_);
  ImGui::SameLine();
  if (ImGui::Button(ICON_FA_FOLDER_OPEN "##BrowseSpawnsXml",
                    ImVec2(frame_h, frame_h))) {
    NFD::UniquePath out_path;
    constexpr std::array<nfdfilteritem_t, 1> filters = {
        {{"XML Files", "xml"}}};
    if (NFD::OpenDialog(out_path, filters.data(),
                        static_cast<nfdfiltersize_t>(filters.size())) ==
        NFD_OKAY) {
      path_buffer_ = out_path.get();
      last_checked_path_.clear();
    }
  }
  Utils::SetTooltipOnHover("Browse for a spawns XML file...",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  updateSourcePathValidation();
}

void ImportMonstersDialog::renderMergeModeSection() {
  ImGui::TextUnformatted(ICON_FA_CODE_MERGE " Merge Mode");

  const int mode = static_cast<int>(options_.merge_mode);
  if (ImGui::RadioButton("Replace all spawns", mode == 0)) {
    options_.merge_mode = MergeMode::ReplaceAll;
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  Utils::SetTooltipOnHover(
      "Clear all existing spawns and creatures and replace with imported ones");

  if (ImGui::RadioButton("Merge with existing", mode == 1)) {
    options_.merge_mode = MergeMode::Merge;
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  Utils::SetTooltipOnHover("Add imported spawns and creatures to existing ones");

  if (ImGui::RadioButton("Skip duplicates", mode == 2)) {
    options_.merge_mode = MergeMode::SkipDuplicates;
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  Utils::SetTooltipOnHover(
      "Only import spawns and creatures at positions without existing conflicts");
}

ImportMonstersDialog::Result ImportMonstersDialog::renderFooter(float frame_h) {
  Result result = Result::None;
  const ImGuiStyle &style = ImGui::GetStyle();

  // Pattern A right-aligned equal-width cluster: [Import] [Cancel]
  const char *import_label = ICON_FA_FILE_IMPORT " Import";
  const char *cancel_label = ICON_FA_XMARK " Cancel";
  const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
  const float button_width = std::max({
      100.0f,
      ImGui::CalcTextSize(import_label).x + pad_x,
      ImGui::CalcTextSize(cancel_label).x + pad_x,
  });
  const float total_width = button_width * 2.0f + style.ItemSpacing.x;
  ImGui::SetCursorPosX(
      ImGui::GetCursorPosX() +
      std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width));

  const bool can_import = !options_.source_path.empty() && source_file_exists_;
  const bool window_focused =
      ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
  const bool enter_confirm =
      can_import && window_focused && !ImGui::IsAnyItemActive() &&
      (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
       ImGui::IsKeyPressed(ImGuiKey_KeypadEnter));

  ImGui::BeginDisabled(!can_import);
  ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  if (ImGui::Button(import_label, ImVec2(button_width, frame_h)) ||
      enter_confirm) {
    options_.source_path = MapEditor::Utils::toUtf8Path(path_buffer_);
    result = Result::Confirmed;
    ImGui::CloseCurrentPopup();
    is_open_ = false;
  }
  ImGui::PopStyleColor(4);
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      can_import ? "Import spawns into the active map (Enter)"
                 : "Select an existing XML file to import first",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine();
  if (ImGui::Button(cancel_label, ImVec2(button_width, frame_h)) ||
      (window_focused && !ImGui::IsAnyItemActive() &&
       ImGui::IsKeyPressed(ImGuiKey_Escape))) {
    result = Result::Cancelled;
    ImGui::CloseCurrentPopup();
    is_open_ = false;
  }
  Utils::SetTooltipOnHover("Cancel import (Esc)",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  return result;
}

ImportMonstersDialog::Result ImportMonstersDialog::render() {
  if (!should_open_ && !is_open_) {
    return Result::None;
  }

  Result result = Result::None;

  if (should_open_) {
    ImGui::OpenPopup(kPopupTitle);
    should_open_ = false;
    is_open_ = true;
  }

  const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(460.0f, 0.0f), ImGuiCond_Appearing);

  if (ImGui::BeginPopupModal(kPopupTitle, nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    const float frame_h = ImGui::GetFrameHeight();

    renderFileSection(frame_h);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    renderMergeModeSection();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    result = renderFooter(frame_h);

    ImGui::EndPopup();
  } else if (is_open_) {
    is_open_ = false;
    result = Result::Cancelled;
  }

  return result;
}

} // namespace MapEditor::UI
