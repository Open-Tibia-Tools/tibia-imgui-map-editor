#include "ExportMinimapDialog.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <filesystem>
#include <format>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <system_error>

namespace MapEditor::UI {

namespace SC = SemanticColors;

namespace {
constexpr std::array<int, 6> kImageSizes = {512,  1024, 2048,
                                            4096, 8192, 16384};
constexpr std::array<const char *, 6> kImageSizeLabels = {
    "512 x 512",   "1024 x 1024", "2048 x 2048",
    "4096 x 4096", "8192 x 8192", "16384 x 16384"};
} // namespace

void ExportMinimapDialog::show(const std::string &default_dir,
                               const std::string &default_base,
                               int16_t /*current_floor*/) {
  output_dir_.assign(MapEditor::Utils::stripSurroundingQuotes(default_dir));
  base_name_ = default_base.empty() ? std::string("minimap") : default_base;
  options_.floors.fill(true);
  options_.show_all_floors = false;
  options_.shade_adjacent_floors = false;
  options_.export_chunks = true;
  options_.export_full_image = true;
  image_size_idx_ = 1; // 1024 x 1024
  options_.chunk_size = kImageSizes[image_size_idx_];

  last_checked_dir_.clear();
  output_dir_exists_ = false;
  status_msg_.clear();
  status_is_error_ = false;
  is_open_ = true;
  should_open_ = true;
  should_close_ = false;
  escape_guard_.reset();
  updateValidation();
}

void ExportMinimapDialog::close() {
  file_dialog_owner_.cancelPending();
  is_open_ = false;
  should_open_ = false;
  should_close_ = false;
  escape_guard_.reset();
}

void ExportMinimapDialog::setStatus(const std::string &msg, bool is_error) {
  status_msg_ = msg;
  status_is_error_ = is_error;
}

void ExportMinimapDialog::updateValidation() {
  const std::string_view dir_sv =
      MapEditor::Utils::stripSurroundingQuotes(output_dir_);
  if (dir_sv != last_checked_dir_) {
    last_checked_dir_.assign(dir_sv);
    if (dir_sv.empty()) {
      output_dir_exists_ = false;
    } else {
      std::error_code ec;
      const auto dir_path = MapEditor::Utils::toUtf8Path(dir_sv);
      output_dir_exists_ =
          std::filesystem::exists(dir_path, ec) &&
          std::filesystem::is_directory(dir_path, ec) && !ec;
    }
  }

  if (dir_sv.empty()) {
    validation_error_ = "Type or select an output folder.";
    return;
  }
  if (base_name_.empty()) {
    validation_error_ = "Type a name for the file.";
    return;
  }
  if (MapEditor::Utils::hasOsIllegalFilenameChar(base_name_)) {
    validation_error_ = "File name contains invalid characters.";
    return;
  }
  if (!output_dir_exists_) {
    validation_error_ = "Output folder not found.";
    return;
  }
  const bool any_floor =
      std::any_of(options_.floors.begin(), options_.floors.end(),
                  [](bool v) { return v; });
  if (!any_floor) {
    validation_error_ = "Select at least one floor.";
    return;
  }
  validation_error_.clear();
}

void ExportMinimapDialog::renderLeftColumn() {
  const ImGuiStyle &style = ImGui::GetStyle();
  const float frame_h = ImGui::GetFrameHeight();

  // 1. Output Folder box
  if (ImGui::BeginChild("##OutFolderBox", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_Borders |
                            ImGuiChildFlags_AutoResizeY)) {
    ImGui::TextUnformatted("Output Folder");
    ImGui::SetNextItemWidth(std::max(
        80.0f, ImGui::GetContentRegionAvail().x - frame_h - style.ItemSpacing.x));
    if (ImGui::InputText("##OutputDir", &output_dir_)) {
      status_msg_.clear();
    }
    ImGui::SameLine();
    const bool browse_enabled = (file_dialog_service_ != nullptr);
    ImGui::BeginDisabled(!browse_enabled);
    if (ImGui::Button(ICON_FA_FOLDER_OPEN "##BrowseExportDir",
                      ImVec2(frame_h, frame_h)) &&
        browse_enabled) {
      Core::OpenFolderDialogOptions opts;
      const std::string_view cleaned_dir =
          MapEditor::Utils::stripSurroundingQuotes(output_dir_);
      if (!cleaned_dir.empty()) {
        opts.default_directory = MapEditor::Utils::toUtf8Path(cleaned_dir);
      }
      file_dialog_service_->showOpenFolderDialog(
          opts, file_dialog_owner_.token(),
          [this](const Core::FileDialogResult &res) {
            if (!is_open_) {
              return;
            }
            if (res.outcome == Core::FileDialogOutcome::Error) {
              setStatus(res.error.empty() ? "Failed to open folder dialog."
                                          : res.error,
                        true);
              return;
            }
            if (!res.isSelected()) {
              return;
            }
            output_dir_ = MapEditor::Utils::fromUtf8Path(res.firstPath());
            last_checked_dir_.clear();
            status_msg_.clear();
            status_is_error_ = false;
          });
    }
    ImGui::EndDisabled();
    Utils::SetActionTooltip(browse_enabled, "Select output folder...",
                            "File dialog service is unavailable");
  }
  ImGui::EndChild();

  ImGui::Spacing();

  // 2. File Name box
  if (ImGui::BeginChild("##FileNameBox", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_Borders |
                            ImGuiChildFlags_AutoResizeY)) {
    ImGui::TextUnformatted("File Name");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputText("##BaseName", &base_name_)) {
      status_msg_.clear();
    }
  }
  ImGui::EndChild();

  ImGui::Spacing();

  // 3. Format TabBar (PNG | JPG | OTMM)
  if (ImGui::BeginTabBar("##ExportFormatTabs")) {
    auto renderImageOptions = [&](Services::MinimapExportFormat fmt) {
      options_.format = fmt;
      const float tab_h = std::max(80.0f, ImGui::GetContentRegionAvail().y);
      if (ImGui::BeginChild("##ImgOptsBox", ImVec2(0.0f, tab_h),
                            ImGuiChildFlags_Borders)) {
        ImGui::TextUnformatted("Image Size");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::Combo("##ImageSize", &image_size_idx_,
                         kImageSizeLabels.data(),
                         static_cast<int>(kImageSizeLabels.size()))) {
          image_size_idx_ = std::clamp(
              image_size_idx_, 0, static_cast<int>(kImageSizes.size()) - 1);
          options_.chunk_size = kImageSizes[image_size_idx_];
        }
        ImGui::Spacing();
        ImGui::Checkbox("Enable show all floors during export",
                        &options_.show_all_floors);
        ImGui::BeginDisabled(!options_.show_all_floors);
        ImGui::Checkbox("Apply shade to adjacent floors",
                        &options_.shade_adjacent_floors);
        ImGui::EndDisabled();
        Utils::SetActionTooltip(
            options_.show_all_floors,
            "Shade lower floors beneath the current floor during export",
            "Enable 'Enable show all floors during export' first");
      }
      ImGui::EndChild();
    };

    if (ImGui::BeginTabItem("PNG")) {
      renderImageOptions(Services::MinimapExportFormat::Png);
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("JPG")) {
      renderImageOptions(Services::MinimapExportFormat::Jpg);
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("OTMM")) {
      options_.format = Services::MinimapExportFormat::Otmm;
      const float tab_h = std::max(80.0f, ImGui::GetContentRegionAvail().y);
      if (ImGui::BeginChild("##OtmmOptsBox", ImVec2(0.0f, tab_h),
                            ImGuiChildFlags_Borders)) {
        Typography::ScopedFont small_font(Typography::Role::Small);
        ImGui::PushStyleColor(ImGuiCol_Text, SC::MutedText());
        ImGui::TextWrapped(
            "OTClient .otmm v1 stores 64x64 zlib-compressed blocks with "
            "walkability flags and ground speeds.");
        ImGui::PopStyleColor();
      }
      ImGui::EndChild();
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }
}

void ExportMinimapDialog::renderAreaColumn(float body_h) {
  if (ImGui::BeginChild("##ExportAreaBox", ImVec2(0.0f, body_h),
                        ImGuiChildFlags_Borders)) {
    ImGui::TextUnformatted("Area");
    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::BeginTable("##ExportFloorGrid", 2,
                          ImGuiTableFlags_SizingStretchSame)) {
      ImGui::TableNextRow();

      ImGui::TableSetColumnIndex(0);
      ImGui::TextDisabled("Surface floors");
      ImGui::Spacing();
      for (int z = 0; z <= 7; ++z) {
        ImGui::PushID(z);
        std::array<char, 16> lbl{};
        const auto res =
            std::format_to_n(lbl.data(), lbl.size() - 1, "Floor {}", z);
        *res.out = '\0';
        ImGui::Checkbox(lbl.data(), &options_.floors[z]);
        ImGui::PopID();
      }

      ImGui::TableSetColumnIndex(1);
      ImGui::TextDisabled("Underground floors");
      ImGui::Spacing();
      for (int z = 8; z <= 15; ++z) {
        ImGui::PushID(z);
        std::array<char, 16> lbl{};
        const auto res =
            std::format_to_n(lbl.data(), lbl.size() - 1, "Floor {}", z);
        *res.out = '\0';
        ImGui::Checkbox(lbl.data(), &options_.floors[z]);
        ImGui::PopID();
      }

      ImGui::EndTable();
    }
  }
  ImGui::EndChild();
}

ExportMinimapDialog::Result
ExportMinimapDialog::render(const Domain::ChunkedMap *map) {
  if (should_close_) {
    file_dialog_owner_.cancelPending();
    should_close_ = false;
    should_open_ = false;
    is_open_ = false;
    escape_guard_.reset();
    return Result::None;
  }
  if (!is_open_ && !should_open_) {
    return Result::None;
  }

  Result result = Result::None;
  const bool focus_on_open = should_open_;
  should_open_ = false;
  is_open_ = true;

  Utils::prepareCenteredDialogWindow(ImVec2(660.0f, 430.0f), focus_on_open,
                                     ImGuiCond_Appearing, ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(600.0f, 410.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));

  constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                      ImGuiWindowFlags_NoScrollbar |
                                      ImGuiWindowFlags_NoScrollWithMouse;
  bool keep_open = true;
  if (ImGui::Begin(ICON_FA_FILE_EXPORT " Export Minimap###ExportMinimapDialog",
                   &keep_open, kFlags)) {
    const ImGuiStyle &style = ImGui::GetStyle();

    updateValidation();

    // Reserved single-line validation/error banner (never shifts layout).
    if (!validation_error_.empty()) {
      ImGui::TextColored(SC::DangerText(), "%s", validation_error_.c_str());
    } else if (!status_msg_.empty() && status_is_error_) {
      ImGui::TextColored(SC::DangerText(), "%s", status_msg_.c_str());
    } else {
      ImGui::Dummy(ImVec2(0.0f, ImGui::GetTextLineHeight()));
    }
    ImGui::Spacing();

    const float footer_h =
        ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
    const float body_h =
        std::max(220.0f, ImGui::GetContentRegionAvail().y - footer_h);

    if (ImGui::BeginTable("##ExportMinimapCols", 2,
                          ImGuiTableFlags_SizingStretchProp)) {
      ImGui::TableSetupColumn("Left", ImGuiTableColumnFlags_WidthStretch, 0.54f);
      ImGui::TableSetupColumn("Right", ImGuiTableColumnFlags_WidthStretch,
                              0.46f);
      ImGui::TableNextRow();

      ImGui::TableSetColumnIndex(0);
      if (ImGui::BeginChild("##ExportLeftCol", ImVec2(0.0f, body_h),
                            ImGuiChildFlags_None,
                            ImGuiWindowFlags_NoScrollbar)) {
        renderLeftColumn();
      }
      ImGui::EndChild();

      ImGui::TableSetColumnIndex(1);
      renderAreaColumn(body_h);

      ImGui::EndTable();
    }

    // Pinned Pattern A CTA-first footer: [Export] [Cancel]
    ImGui::Separator();
    ImGui::Spacing();

    const bool can_export = (map != nullptr) && validation_error_.empty();
    const std::string_view export_disabled_tip =
        !validation_error_.empty() ? std::string_view(validation_error_)
                                   : std::string_view("No active map loaded.");
    const std::array<Utils::ModalButtonSpec, 2> footer_buttons{{
        {
            .label = ICON_FA_CHECK " Export",
            .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
            .disabled = !can_export,
            .enabled_tooltip = "Export minimap with current settings",
            .disabled_tooltip = export_disabled_tip,
        },
        {
            .label = ICON_FA_XMARK " Cancel",
            .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
            .enabled_tooltip = "Cancel minimap export (Esc)",
        },
    }};
    const int clicked = Utils::renderPatternAFooter(footer_buttons, nullptr, 96.0f);
    const bool esc_cancel = escape_guard_.consumeEscapeIfSafe();
    if (clicked == 0) {
      options_.output_dir = MapEditor::Utils::toUtf8Path(
          MapEditor::Utils::stripSurroundingQuotes(output_dir_));
      options_.base_name = base_name_;
      options_.chunk_size = kImageSizes[image_size_idx_];
      result = Result::Export;
    } else if (clicked == 1 || esc_cancel) {
      file_dialog_owner_.cancelPending();
      result = Result::Cancelled;
      is_open_ = false;
      escape_guard_.reset();
    }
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
