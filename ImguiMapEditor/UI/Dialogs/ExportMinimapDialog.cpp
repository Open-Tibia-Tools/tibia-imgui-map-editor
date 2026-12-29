#include "ExportMinimapDialog.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "Utils/PathUtf8.h"
#include "Utils/StringCopy.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <filesystem>
#include <format>
#include <imgui.h>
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
  Utils::copyTruncate(output_dir_buf_, default_dir);
  Utils::copyTruncate(base_name_buf_,
                      default_base.empty() ? "minimap" : default_base);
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
  should_open_ = true;
  should_close_ = false;
  updateValidation();
}

void ExportMinimapDialog::close() {
  file_dialog_owner_.cancelPending();
  is_open_ = false;
  should_close_ = true;
}

void ExportMinimapDialog::setStatus(const std::string &msg, bool is_error) {
  status_msg_ = msg;
  status_is_error_ = is_error;
}

void ExportMinimapDialog::updateValidation() {
  const std::string dir_str(output_dir_buf_.data());
  if (dir_str != last_checked_dir_) {
    last_checked_dir_ = dir_str;
    if (dir_str.empty()) {
      output_dir_exists_ = false;
    } else {
      std::error_code ec;
      const auto dir_path = Utils::toUtf8Path(dir_str);
      output_dir_exists_ =
          std::filesystem::exists(dir_path, ec) &&
          std::filesystem::is_directory(dir_path, ec) && !ec;
    }
  }

  if (output_dir_buf_[0] == '\0') {
    validation_error_ = "Type or select an output folder.";
    return;
  }
  if (base_name_buf_[0] == '\0') {
    validation_error_ = "Type a name for the file.";
    return;
  }
  const std::string name_str(base_name_buf_.data());
  if (name_str.find_first_of("<>:\"/\\|?*") != std::string::npos) {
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
    if (ImGui::InputText("##OutputDir", output_dir_buf_.data(),
                         output_dir_buf_.size())) {
      status_msg_.clear();
    }
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_FOLDER_OPEN "##BrowseExportDir",
                      ImVec2(frame_h, frame_h)) &&
        file_dialog_service_) {
      Core::OpenFolderDialogOptions opts;
      if (output_dir_buf_[0] != '\0') {
        opts.default_directory =
            MapEditor::Utils::toUtf8Path(output_dir_buf_.data());
      }
      file_dialog_service_->showOpenFolderDialog(
          opts, file_dialog_owner_.token(),
          [this](const Core::FileDialogResult &res) {
            if (!res.isSelected() || !is_open_) {
              return;
            }
            MapEditor::Utils::copyTruncate(
                output_dir_buf_,
                MapEditor::Utils::fromUtf8Path(res.firstPath()));
            last_checked_dir_.clear();
            status_msg_.clear();
          });
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Select output folder...");
    }
  }
  ImGui::EndChild();

  ImGui::Spacing();

  // 2. File Name box
  if (ImGui::BeginChild("##FileNameBox", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_Borders |
                            ImGuiChildFlags_AutoResizeY)) {
    ImGui::TextUnformatted("File Name");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputText("##BaseName", base_name_buf_.data(),
                         base_name_buf_.size())) {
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
  Result result = Result::None;

  if (should_open_) {
    ImGui::OpenPopup(ICON_FA_FILE_EXPORT " Export Minimap###ExportMinimapDialog");
    should_open_ = false;
    is_open_ = true;
  }

  const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(660.0f, 430.0f), ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(600.0f, 410.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));

  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse |
                                 ImGuiWindowFlags_NoScrollbar |
                                 ImGuiWindowFlags_NoScrollWithMouse;
  if (ImGui::BeginPopupModal(
          ICON_FA_FILE_EXPORT " Export Minimap###ExportMinimapDialog", &is_open_,
          flags)) {
    if (should_close_) {
      file_dialog_owner_.cancelPending();
      should_close_ = false;
      is_open_ = false;
      ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
      return Result::None;
    }

    const ImGuiStyle &style = ImGui::GetStyle();
    const float frame_h = ImGui::GetFrameHeight();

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

    const char *export_lbl = ICON_FA_CHECK " Export";
    const char *cancel_lbl = ICON_FA_XMARK " Cancel";
    const float pad = style.FramePadding.x * 2.0f + 16.0f;
    const float btn_w = std::max({96.0f, ImGui::CalcTextSize(export_lbl).x + pad,
                                  ImGui::CalcTextSize(cancel_lbl).x + pad});
    const float total_w = btn_w * 2.0f + style.ItemSpacing.x;
    ImGui::SetCursorPosX(
        ImGui::GetCursorPosX() +
        std::max(0.0f, ImGui::GetContentRegionAvail().x - total_w));

    const bool can_export = (map != nullptr) && validation_error_.empty();
    ImGui::BeginDisabled(!can_export);
    ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
    if (ImGui::Button(export_lbl, ImVec2(btn_w, frame_h))) {
      options_.output_dir = output_dir_buf_.data();
      options_.base_name = base_name_buf_.data();
      options_.chunk_size = kImageSizes[image_size_idx_];
      result = Result::Export;
    }
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
        !can_export) {
      ImGui::SetTooltip("%s", !validation_error_.empty()
                                  ? validation_error_.c_str()
                                  : "No active map loaded.");
    }

    ImGui::SameLine();
    if (ImGui::Button(cancel_lbl, ImVec2(btn_w, frame_h)) ||
        (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
         !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape))) {
      file_dialog_owner_.cancelPending();
      result = Result::Cancelled;
      is_open_ = false;
      ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
  } else if (is_open_) {
    file_dialog_owner_.cancelPending();
    is_open_ = false;
    result = Result::Cancelled;
  }

  return result;
}

} // namespace MapEditor::UI
