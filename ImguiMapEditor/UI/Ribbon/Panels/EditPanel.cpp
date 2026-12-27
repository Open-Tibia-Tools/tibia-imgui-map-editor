#include "EditPanel.h"
#include "Core/IActiveSessionProvider.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Core/ISessionPasteView.h"
#include "IconsFontAwesome6.h"
#include "Services/ClipboardService.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Ribbon/Utils/RibbonUtils.h"
#include <format>
#include <imgui.h>
#include <iterator>

namespace MapEditor {
namespace UI {
namespace Ribbon {

namespace {
constexpr const char *kUndoEnabledTooltip = "Undo last action (Ctrl+Z)";
constexpr const char *kUndoIdleTooltip = "Undo (Ctrl+Z)";
constexpr const char *kRedoEnabledTooltip = "Redo last undone action (Ctrl+Y)";
constexpr const char *kRedoIdleTooltip = "Redo (Ctrl+Y)";
constexpr const char *kCutIdleTooltip = "Cut (Ctrl+X)";
constexpr const char *kCopyIdleTooltip = "Copy (Ctrl+C)";
constexpr const char *kDeleteIdleTooltip = "Delete (Del)";
constexpr const char *kPasteIdleTooltip = "Paste (Ctrl+V)";
constexpr const char *kPasteGenericTooltip =
    "Paste items from clipboard (Ctrl+V)";
} // namespace

EditPanel::EditPanel(Core::IActiveSessionProvider *session_provider)
    : session_provider_(session_provider) {
  cut_tooltip_.reserve(64);
  copy_tooltip_.reserve(64);
  delete_tooltip_.reserve(64);
  paste_tooltip_.reserve(64);
}

void EditPanel::updateSelectionTooltips(size_t selection_count) {
  if (selection_count == cached_selection_count_) {
    return;
  }
  cached_selection_count_ = selection_count;
  if (selection_count == 0u) {
    return;
  }

  cut_tooltip_.clear();
  std::format_to(std::back_inserter(cut_tooltip_), "Cut {} items (Ctrl+X)",
                 selection_count);

  copy_tooltip_.clear();
  std::format_to(std::back_inserter(copy_tooltip_), "Copy {} items (Ctrl+C)",
                 selection_count);

  delete_tooltip_.clear();
  std::format_to(std::back_inserter(delete_tooltip_), "Delete {} items (Del)",
                 selection_count);
}

void EditPanel::updatePasteTooltip(size_t clipboard_count) {
  if (clipboard_count == cached_clipboard_count_) {
    return;
  }
  cached_clipboard_count_ = clipboard_count;
  if (clipboard_count == 0u) {
    return;
  }

  paste_tooltip_.clear();
  std::format_to(std::back_inserter(paste_tooltip_),
                 "Paste {} items from clipboard (Ctrl+V)", clipboard_count);
}

void EditPanel::Render() {
  auto *history = session_provider_ ? session_provider_->getActiveHistoryView()
                                    : nullptr;
  auto *clipboard = session_provider_
                        ? session_provider_->getClipboardService()
                        : nullptr;
  const bool has_session = history != nullptr;
  const bool has_selection =
      has_session && !history->getSelectionService().isEmpty();
  const bool can_paste = clipboard && clipboard->canPaste();
  const bool can_undo = has_session && history->canUndo();
  const bool can_redo = has_session && history->canRedo();

  // Undo/Redo
  const char *undo_tooltip = can_undo ? kUndoEnabledTooltip : kUndoIdleTooltip;
  Utils::RenderButton(ICON_FA_ROTATE_LEFT, nullptr, can_undo, undo_tooltip,
                      "Nothing to undo", [this]() {
                        if (auto *h = session_provider_
                                          ? session_provider_->getActiveHistoryView()
                                          : nullptr) {
                          h->undo();
                        }
                      });

  ImGui::SameLine();

  const char *redo_tooltip = can_redo ? kRedoEnabledTooltip : kRedoIdleTooltip;
  Utils::RenderButton(ICON_FA_ROTATE_RIGHT, nullptr, can_redo, redo_tooltip,
                      "Nothing to redo", [this]() {
                        if (auto *h = session_provider_
                                          ? session_provider_->getActiveHistoryView()
                                          : nullptr) {
                          h->redo();
                        }
                      });

  ImGui::SameLine();
  Utils::RenderSeparator();
  ImGui::SameLine();

  const size_t selection_count =
      has_session ? history->getSelectionService().size() : 0u;
  updateSelectionTooltips(selection_count);

  // Cut/Copy/Paste
  const char *cut_tooltip =
      selection_count > 0u ? cut_tooltip_.c_str() : kCutIdleTooltip;
  Utils::RenderButton(ICON_FA_SCISSORS, nullptr, has_selection, cut_tooltip,
                      "Select items first", [this]() {
                        if (!session_provider_) {
                          return;
                        }
                        auto *doc = session_provider_->getActiveDocumentView();
                        auto *h = session_provider_->getActiveHistoryView();
                        auto *clip = session_provider_->getClipboardService();
                        if (doc && h && clip) {
                          clip->cut(*doc, *h);
                        }
                      });

  ImGui::SameLine();

  const char *copy_tooltip =
      selection_count > 0u ? copy_tooltip_.c_str() : kCopyIdleTooltip;
  Utils::RenderButton(ICON_FA_COPY, nullptr, has_selection, copy_tooltip,
                      "Select items first", [this]() {
                        if (!session_provider_) {
                          return;
                        }
                        auto *doc = session_provider_->getActiveDocumentView();
                        auto *h = session_provider_->getActiveHistoryView();
                        auto *clip = session_provider_->getClipboardService();
                        if (doc && h && clip) {
                          clip->copy(*doc, *h);
                        }
                      });

  ImGui::SameLine();

  const char *paste_tooltip = kPasteIdleTooltip;
  if (can_paste) {
    const size_t clipboard_size = clipboard->getItemCount();
    if (clipboard_size > 0u) {
      updatePasteTooltip(clipboard_size);
      paste_tooltip = paste_tooltip_.c_str();
    } else {
      paste_tooltip = kPasteGenericTooltip;
    }
  }

  Utils::RenderButton(ICON_FA_PASTE, nullptr, can_paste, paste_tooltip,
                      "Clipboard is empty", [this]() {
                        if (!session_provider_) {
                          return;
                        }
                        auto *paste_view =
                            session_provider_->getActivePasteView();
                        auto *clip = session_provider_->getClipboardService();
                        if (paste_view && clip) {
                          clip->paste(*paste_view);
                        }
                      });

  ImGui::SameLine();
  Utils::RenderSeparator();
  ImGui::SameLine();

  // Delete
  const char *delete_tooltip =
      selection_count > 0u ? delete_tooltip_.c_str() : kDeleteIdleTooltip;
  Utils::RenderButton(ICON_FA_TRASH, nullptr, has_selection, delete_tooltip,
                      "Select items first", [this]() {
                        if (auto *h = session_provider_
                                          ? session_provider_->getActiveHistoryView()
                                          : nullptr) {
                          h->deleteSelection();
                        }
                      });

  ImGui::SameLine();

  // Deselect
  Utils::RenderButton(ICON_FA_ERASER, nullptr, has_selection,
                      "Deselect All (Esc)", "Nothing selected", [this]() {
                        if (auto *h = session_provider_
                                          ? session_provider_->getActiveHistoryView()
                                          : nullptr) {
                          h->clearSelection();
                        }
                      });

  ImGui::SameLine();
  Utils::RenderSeparator();
  ImGui::SameLine();

  // Replace Items (works without selection)
  Utils::RenderButton(ICON_FA_ARROWS_ROTATE, nullptr, has_session,
                      "Replace Items... (Ctrl+Shift+F)", "Open a map first",
                      [this]() {
                        if (on_replace_items_) {
                          on_replace_items_();
                        }
                      });
}

} // namespace Ribbon
} // namespace UI
} // namespace MapEditor
