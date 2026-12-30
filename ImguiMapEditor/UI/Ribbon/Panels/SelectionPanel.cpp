#include "SelectionPanel.h"
#include "Core/IActiveSessionProvider.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/SelectionMode.h"
#include "IconsFontAwesome6.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include "UI/Ribbon/Utils/RibbonUtils.h"
#include <format>
#include <imgui.h>
#include <iterator>

namespace MapEditor {
namespace UI {
namespace Ribbon {

SelectionPanel::SelectionPanel(Domain::SelectionSettings &selection_settings,
                               Core::IActiveSessionProvider *session_provider,
                               const Services::ViewSettings *view_settings)
    : selection_settings_(selection_settings),
      session_provider_(session_provider), view_settings_(view_settings) {
  clear_label_buf_.reserve(32);
}

void SelectionPanel::Render() {
  auto *history = session_provider_ ? session_provider_->getActiveHistoryView()
                                    : nullptr;
  const bool has_selection =
      history && !history->getSelectionService().isEmpty();

  // Selection Type: Smart vs Pixel Perfect (Radio behavior)
  bool is_smart = !selection_settings_.use_pixel_perfect;
  Utils::RenderRadioButton(
      ICON_FA_WAND_MAGIC_SPARKLES, is_smart,
      "Smart Selection\nContext-sensitive logical selection\nPriority: "
      "Spawn > Creature > Top Item > Ground",
      [this]() { selection_settings_.use_pixel_perfect = false; },
      "##SmartSelection");

  ImGui::SameLine();

  bool is_pixel_perfect = selection_settings_.use_pixel_perfect;
  Utils::RenderRadioButton(
      ICON_FA_CROSSHAIRS, is_pixel_perfect,
      "Pixel Perfect Selection\nUse sprite hit testing to select\nthe exact "
      "item under cursor",
      [this]() { selection_settings_.use_pixel_perfect = true; },
      "##PixelPerfect");

  ImGui::SameLine();
  Utils::RenderSeparator();
  ImGui::SameLine();

  // Floor scope toggle (Radio behavior)
  bool current_floor = selection_settings_.floor_scope ==
                       Domain::SelectionFloorScope::CurrentFloor;
  Utils::RenderRadioButton(
      ICON_FA_LAYER_GROUP, current_floor,
      "Select Current Floor Only\nLimit selection to the active Z-level",
      [this]() {
        selection_settings_.floor_scope =
            Domain::SelectionFloorScope::CurrentFloor;
      },
      "##CurrentFloor");

  ImGui::SameLine();

  const bool multi_floor_enabled =
      !view_settings_ || view_settings_->show_all_floors;
  static constexpr const char *kMultiFloorDisabledTip =
      "Enable Show all Floors (Ctrl+W) to select across multiple floors";

  bool visible_floors = selection_settings_.floor_scope ==
                        Domain::SelectionFloorScope::VisibleFloors;
  Utils::RenderRadioButton(
      ICON_FA_CUBES, visible_floors,
      "Select Visible Floors\nSelect items across all visible Z-levels",
      [this]() {
        selection_settings_.floor_scope =
            Domain::SelectionFloorScope::VisibleFloors;
      },
      "##VisibleFloors", multi_floor_enabled, kMultiFloorDisabledTip);

  ImGui::SameLine();

  bool floors_below = selection_settings_.floor_scope ==
                      Domain::SelectionFloorScope::AllFloors;
  Utils::RenderRadioButton(
      ICON_FA_ARROW_DOWN, floors_below,
      "Select Floors Below\nSelect current floor and all floors below",
      [this]() {
        selection_settings_.floor_scope =
            Domain::SelectionFloorScope::AllFloors;
      },
      "##FloorsBelow", multi_floor_enabled, kMultiFloorDisabledTip);

  ImGui::SameLine();

  Utils::RenderToggleButton(
      ICON_FA_UP_RIGHT_AND_DOWN_LEFT_FROM_CENTER,
      selection_settings_.compensated,
      "Compensate Selection\nCompensate diagonal floor parallax when selecting "
      "across multiple floors",
      [this]() {
        selection_settings_.compensated = !selection_settings_.compensated;
      },
      "##CompensateSelection");

  ImGui::SameLine();
  Utils::RenderSeparator();
  ImGui::SameLine();

  // Clear Selection with count (cached scratch buffer, 0 allocs per frame)
  static constexpr const char *kDefaultClearLabel = " Clear";
  const char *clear_label = kDefaultClearLabel;
  if (has_selection) {
    const size_t count = history->getSelectionService().size();
    if (count != cached_selection_count_) {
      cached_selection_count_ = count;
      clear_label_buf_.clear();
      std::format_to(std::back_inserter(clear_label_buf_), " Clear ({})",
                     count);
    }
    clear_label = clear_label_buf_.c_str();
  }

  Utils::RenderButton(ICON_FA_XMARK, clear_label, has_selection,
                      "Clear Selection (Esc)", "Nothing selected", [this]() {
                        if (auto *h = session_provider_
                                          ? session_provider_->getActiveHistoryView()
                                          : nullptr) {
                          h->clearSelection();
                        }
                      });
}

} // namespace Ribbon
} // namespace UI
} // namespace MapEditor
