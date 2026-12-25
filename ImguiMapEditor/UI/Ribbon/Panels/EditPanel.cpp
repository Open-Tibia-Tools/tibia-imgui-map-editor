#include "EditPanel.h"
#include "Core/IActiveSessionProvider.h"
#include "Core/IEditorSessionView.h"
#include "Domain/Position.h"
#include "IconsFontAwesome6.h"
#include "Services/ClipboardService.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Ribbon/Utils/RibbonUtils.h"
#include <cmath>
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor {
namespace UI {
namespace Ribbon {

namespace {
std::string MakeSelectionTooltip(const char* action, const char* shortcut, size_t count) {
    if (count > 0) {
        return std::format("{} {} items ({})", action, count, shortcut);
    }
    return std::format("{} ({})", action, shortcut);
}
} // namespace

EditPanel::EditPanel(Core::IActiveSessionProvider *session_provider)
    : session_provider_(session_provider) {}

void EditPanel::Render() {
  auto *active_session = session_provider_
                             ? session_provider_->getActiveSessionView()
                             : nullptr;
  auto *clipboard = session_provider_
                        ? session_provider_->getClipboardService()
                        : nullptr;
  const bool has_session = active_session != nullptr;
  const bool has_selection =
      has_session && !active_session->getSelectionService().isEmpty();
  const bool can_paste = clipboard && clipboard->canPaste();
  const bool can_undo = has_session && active_session->canUndo();
  const bool can_redo = has_session && active_session->canRedo();

  // Undo/Redo
  std::string undo_tooltip = "Undo (Ctrl+Z)";
  if (can_undo) {
      undo_tooltip = "Undo last action (Ctrl+Z)";
  }

  Utils::RenderButton(ICON_FA_ROTATE_LEFT, nullptr, can_undo, undo_tooltip.c_str(),
                      "Nothing to undo", [this]() {
                        if (auto *session = session_provider_
                                                ? session_provider_->getActiveSessionView()
                                                : nullptr) {
                          session->undo();
                        }
                      });

  ImGui::SameLine();

  std::string redo_tooltip = "Redo (Ctrl+Y)";
  if (can_redo) {
      redo_tooltip = "Redo last undone action (Ctrl+Y)";
  }

  Utils::RenderButton(ICON_FA_ROTATE_RIGHT, nullptr, can_redo, redo_tooltip.c_str(),
                      "Nothing to redo", [this]() {
                        if (auto *session = session_provider_
                                                ? session_provider_->getActiveSessionView()
                                                : nullptr) {
                          session->redo();
                        }
                      });

  ImGui::SameLine();
  Utils::RenderSeparator();
  ImGui::SameLine();

  size_t selection_count = 0;
  if (has_session) {
      selection_count = active_session->getSelectionService().size();
  }

  // Cut/Copy/Paste
  std::string cut_tooltip = MakeSelectionTooltip("Cut", "Ctrl+X", selection_count);

  Utils::RenderButton(ICON_FA_SCISSORS, nullptr, has_selection, cut_tooltip.c_str(),
                      "Select items first", [this]() {
                        if (!session_provider_) {
                          return;
                        }
                        auto *session = session_provider_->getActiveSessionView();
                        auto *clip = session_provider_->getClipboardService();
                        if (session && clip) {
                          clip->cut(*session);
                        }
                      });

  ImGui::SameLine();

  std::string copy_tooltip = MakeSelectionTooltip("Copy", "Ctrl+C", selection_count);

  Utils::RenderButton(ICON_FA_COPY, nullptr, has_selection, copy_tooltip.c_str(),
                      "Select items first", [this]() {
                        if (!session_provider_) {
                          return;
                        }
                        auto *session = session_provider_->getActiveSessionView();
                        auto *clip = session_provider_->getClipboardService();
                        if (session && clip) {
                          clip->copy(*session);
                        }
                      });

  ImGui::SameLine();

  // Determine paste tooltip text
  std::string paste_tooltip = "Paste (Ctrl+V)";
  if (can_paste) {
      const size_t clipboard_size = clipboard->getItemCount();
      if (clipboard_size > 0) {
          paste_tooltip = std::format("Paste {} items from clipboard (Ctrl+V)", clipboard_size);
      } else {
          paste_tooltip = "Paste items from clipboard (Ctrl+V)";
      }
  }

  Utils::RenderButton(ICON_FA_PASTE, nullptr, can_paste, paste_tooltip.c_str(),
                      "Clipboard is empty", [this]() {
                        if (!session_provider_) {
                          return;
                        }
                        auto *session = session_provider_->getActiveSessionView();
                        auto *clip = session_provider_->getClipboardService();
                        if (session && clip) {
                          const auto &view = session->getViewState();
                          Domain::Position target_pos{
                              static_cast<int32_t>(std::floor(view.camera_x)),
                              static_cast<int32_t>(std::floor(view.camera_y)),
                              static_cast<int16_t>(view.current_floor)};
                          clip->paste(*session, target_pos);
                        }
                      });

  ImGui::SameLine();
  Utils::RenderSeparator();
  ImGui::SameLine();

  // Delete
  std::string delete_tooltip = MakeSelectionTooltip("Delete", "Del", selection_count);

  Utils::RenderButton(ICON_FA_TRASH, nullptr, has_selection, delete_tooltip.c_str(),
                      "Select items first", [this]() {
                        if (auto *session = session_provider_
                                                ? session_provider_->getActiveSessionView()
                                                : nullptr) {
                          session->deleteSelection();
                        }
                      });

  ImGui::SameLine();

  // Deselect
  Utils::RenderButton(ICON_FA_ERASER, nullptr, has_selection, "Deselect All (Esc)",
                      "Nothing selected", [this]() {
                        if (auto *session = session_provider_
                                                ? session_provider_->getActiveSessionView()
                                                : nullptr) {
                          session->clearSelection();
                        }
                      });
}

} // namespace Ribbon
} // namespace UI
} // namespace MapEditor
