#include "FilePanel.h"
#include "Core/Config.h"
#include "IconsFontAwesome6.h"
#include "UI/Ribbon/Utils/RibbonUtils.h"
#include <imgui.h>

namespace MapEditor {
namespace UI {
namespace Ribbon {

void FilePanel::Render() {
  const bool is_busy = on_check_loading_ && on_check_loading_();
  constexpr const char *kBusyTip = "Operation in progress";
  constexpr const char *kNoMapTip = "No active map";

  Utils::RenderButton(ICON_FA_FILE, " New", !is_busy,
                      "Create a new map (Ctrl+N)", kBusyTip, [this]() {
                        if (on_new_map_) {
                          on_new_map_();
                        }
                      });

  ImGui::SameLine();

  Utils::RenderButton(ICON_FA_FOLDER_OPEN, " Open", !is_busy,
                      "Open an existing map (Ctrl+O)", kBusyTip, [this]() {
                        if (on_open_map_) {
                          on_open_map_();
                        }
                      });

  ImGui::SameLine();

  const bool is_modified =
      has_active_session_ && on_check_modified_ && on_check_modified_();
  const char *save_icon =
      is_modified ? ICON_FA_TRIANGLE_EXCLAMATION : ICON_FA_FLOPPY_DISK;
  const char *save_tooltip =
      is_modified
          ? "Save changes (Ctrl+S)\n" ICON_FA_TRIANGLE_EXCLAMATION
            " You have unsaved changes"
          : "Save the current map (Ctrl+S)";

  if (is_modified) {
    const auto &c = Config::UI::MODIFIED_INDICATOR_COLOR;
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(c.r, c.g, c.b, c.a));
  }

  Utils::RenderButton(
      save_icon, " Save", has_active_session_ && !is_busy, save_tooltip,
      is_busy ? kBusyTip : kNoMapTip, [this]() {
        if (on_save_map_) {
          on_save_map_();
        }
      });

  if (is_modified) {
    ImGui::PopStyleColor();
  }

  ImGui::SameLine();

  Utils::RenderButton(
      ICON_FA_FILE_EXPORT, " Save As", has_active_session_ && !is_busy,
      "Save the current map with a new name (Ctrl+Shift+S)",
      is_busy ? kBusyTip : kNoMapTip, [this]() {
        if (on_save_as_map_) {
          on_save_as_map_();
        }
      });

  ImGui::SameLine();
  Utils::RenderSeparator();
  ImGui::SameLine();

  Utils::RenderButton(
      ICON_FA_XMARK, " Close", has_active_session_ && !is_busy,
      "Close current map (Ctrl+Q)", is_busy ? kBusyTip : kNoMapTip,
      [this]() {
        if (on_close_map_) {
          on_close_map_();
        }
      });
}

} // namespace Ribbon
} // namespace UI
} // namespace MapEditor
