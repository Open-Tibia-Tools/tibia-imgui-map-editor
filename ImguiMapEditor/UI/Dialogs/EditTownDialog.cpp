#include "UI/Dialogs/EditTownDialog.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/TownTempleBrush.h"
#include "Core/Config.h"
#include "Core/ICanvasModeService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Position.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/PickModeBanner.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/StringCopy.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <imgui.h>
#include <limits>
#include <span>
#include <string>
#include <string_view>

namespace MapEditor::UI {
namespace {

constexpr const char *kPopupCreateTitle = "Add Town###EditTownDialog";
constexpr const char *kPopupEditTitle = "Edit Town###EditTownDialog";
constexpr const char *kIdWarnPopupTitle = "Town ID Changed###TownIdWarnDialog";

void formatTownIdBuffer(std::span<char> buf, uint32_t id) noexcept {
  if (buf.empty()) {
    return;
  }
  const auto res = std::format_to_n(buf.data(), buf.size() - 1u, "{}", id);
  *res.out = '\0';
}

[[nodiscard]] uint32_t
resolveInitialNewTownId(const Domain::ChunkedMap &map) noexcept {
  uint32_t next_id = map.getNextTownId();
  if (next_id != 0u && map.getTown(next_id) == nullptr) {
    return next_id;
  }
  for (uint32_t candidate = 1u; candidate < std::numeric_limits<uint32_t>::max();
       ++candidate) {
    if (map.getTown(candidate) == nullptr) {
      return candidate;
    }
  }
  return 1u;
}

} // namespace

std::optional<uint32_t>
EditTownDialog::parseTownId(std::string_view text) noexcept {
  const std::string_view trimmed = MapEditor::Utils::trimAsciiWhitespace(text);
  if (trimmed.empty()) {
    return std::nullopt;
  }
  if (trimmed.front() < '0' || trimmed.front() > '9') {
    return std::nullopt;
  }
  uint32_t value = 0u;
  const char *begin = trimmed.data();
  const char *end = begin + trimmed.size();
  const auto [ptr, ec] = std::from_chars(begin, end, value);
  if (ec != std::errc{} || ptr != end || value == 0u) {
    return std::nullopt;
  }
  return value;
}

void EditTownDialog::setEditId(uint32_t id) noexcept {
  editId_ = id;
  formatTownIdBuffer(idBuf_, editId_);
}

void EditTownDialog::openCreate(const Domain::ChunkedMap &map) {
  isCreateMode_ = true;
  originalId_ = 0;
  nameBuf_[0] = '\0';
  setEditId(resolveInitialNewTownId(map));
  const int maxX = map.getWidth() > 0 ? static_cast<int>(map.getWidth()) : 65535;
  const int maxY = map.getHeight() > 0 ? static_cast<int>(map.getHeight()) : 65535;
  editX_ = std::clamp(std::max(1, static_cast<int>(map.getWidth()) / 2), 1, maxX);
  editY_ = std::clamp(std::max(1, static_cast<int>(map.getHeight()) / 2), 1, maxY);
  editZ_ = Config::Map::GROUND_LAYER;
  ++pickGeneration_;
  isPicking_ = false;
  escape_guard_.reset();
  shouldOpen_ = true;
}

void EditTownDialog::openEdit(const Domain::ChunkedMap &map, uint32_t townId) {
  const auto *town = map.getTown(townId);
  if (!town) {
    return;
  }
  isCreateMode_ = false;
  originalId_ = town->id;
  MapEditor::Utils::copyTruncate(nameBuf_, town->name);
  setEditId(town->id);
  editX_ = town->temple_position.x;
  editY_ = town->temple_position.y;
  editZ_ = town->temple_position.z;
  ++pickGeneration_;
  isPicking_ = false;
  escape_guard_.reset();
  shouldOpen_ = true;
}

void EditTownDialog::startPickFromMap(
    Brushes::BrushController *brushController,
    Core::ICanvasModeService *modeCoordinator) {
  if (!brushController || !modeCoordinator) {
    return;
  }
  shouldOpen_ = false;
  isOpen_ = false;
  isPicking_ = true;
  if (auto *tb = brushController->getTownTempleBrush()) {
    const uint64_t gen = ++pickGeneration_;
    tb->beginPickMode(
        [this, gen](const Domain::Position &pos) {
          if (gen != pickGeneration_) {
            return;
          }
          editX_ = pos.x;
          editY_ = pos.y;
          editZ_ = pos.z;
          isPicking_ = false;
          shouldOpen_ = true;
        },
        [this, gen]() {
          if (gen != pickGeneration_) {
            return;
          }
          isPicking_ = false;
          shouldOpen_ = true;
        });
    modeCoordinator->activateBrush(tb,
                                   Core::BrushActivationReason::TownTemplePick);
  }
}

void EditTownDialog::reset(Brushes::BrushController *brushController,
                           Core::ICanvasModeService *modeCoordinator) {
  ++pickGeneration_;
  if (brushController) {
    if (auto *tb = brushController->getTownTempleBrush()) {
      const bool wasActive = brushController->isCurrentBrush(tb);
      tb->cancelPendingPick();
      tb->setTownId(0);
      if (wasActive && modeCoordinator) {
        if (!modeCoordinator->cancelTownTempleMode()) {
          modeCoordinator->setBaseTool(Core::CanvasBaseTool::Select);
        }
      }
    }
  }
  shouldOpen_ = false;
  isOpen_ = false;
  isPicking_ = false;
  shouldOpenIdWarning_ = false;
  idWarningOpen_ = false;
  originalId_ = 0;
  escape_guard_.reset();
  id_warning_escape_guard_.reset();
}

void EditTownDialog::commitSave(Domain::ChunkedMap *map,
                                Domain::History::HistoryManager *history,
                                bool updateHouses, EditTownResult &result) {
  if (!map) {
    return;
  }
  const std::string trimmedName(MapEditor::Utils::trimAsciiWhitespace(nameBuf_.data()));
  const auto parsedId = parseTownId(idBuf_.data());
  if (!parsedId.has_value()) {
    return;
  }
  const uint32_t newId = *parsedId;
  editId_ = newId;
  const int maxX = map->getWidth() > 0 ? static_cast<int>(map->getWidth()) : 65535;
  const int maxY = map->getHeight() > 0 ? static_cast<int>(map->getHeight()) : 65535;
  const Domain::Position temple{
      std::clamp(editX_, 1, maxX), std::clamp(editY_, 1, maxY),
      static_cast<int16_t>(
          std::clamp(editZ_, static_cast<int>(Config::Map::MIN_FLOOR),
                     static_cast<int>(Config::Map::MAX_FLOOR)))};

  if (isCreateMode_) {
    if (history) {
      history->beginOperation("Create town",
                              Domain::History::ActionType::Properties);
      history->recordTownBefore(map, newId);
    }
    map->addTown(newId, trimmedName, temple);
    if (history) {
      history->endOperation(map);
    }
  } else {
    const auto *existing = map->getTown(originalId_);
    const bool idChanged = (newId != originalId_);
    if (!idChanged && existing && existing->name == trimmedName &&
        existing->temple_position == temple) {
      result.saved = false;
      result.townId = originalId_;
      return;
    }
    if (history) {
      history->beginOperation("Edit town",
                              Domain::History::ActionType::Properties);
      history->recordTownBefore(map, originalId_);
      if (idChanged) {
        history->recordTownBefore(map, newId);
        if (updateHouses) {
          for (uint32_t hid : map->getHouseIdsForTown(originalId_)) {
            history->recordHouseBefore(map, hid);
          }
        }
      }
    }
    if (idChanged) {
      map->changeTownId(originalId_, newId, updateHouses);
    }
    map->updateTown(newId, trimmedName, temple);
    if (history) {
      history->endOperation(map);
    }
  }
  result.saved = true;
  result.townId = newId;
}

void EditTownDialog::renderIdChangeWarning(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *history,
    EditTownResult &result) {
  const bool justOpened = shouldOpenIdWarning_;
  if (shouldOpenIdWarning_) {
    shouldOpenIdWarning_ = false;
    idWarningOpen_ = true;
    id_warning_escape_guard_.reset();
  }
  if (!idWarningOpen_) {
    return;
  }
  Utils::prepareCenteredDialogWindow(ImVec2(0.0f, 0.0f), justOpened,
                                     ImGuiCond_Appearing, ImGuiCond_Appearing);
  constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                      ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoResize;
  if (ImGui::Begin(kIdWarnPopupTitle, nullptr, kFlags)) {
    {
      Typography::ScopedFont body_font(Typography::Role::Body);
      const size_t houseCount = map ? map->countHousesForTown(originalId_) : 0;
      const uint32_t newId = parseTownId(idBuf_.data()).value_or(editId_);
      const std::string msg = std::format(
          "{} house(s) are assigned to Town #{}.\nUpdate their town ID to #{}?",
          houseCount, originalId_, newId);
      ImGui::TextColored(SemanticColors::WarningText(),
                         ICON_FA_TRIANGLE_EXCLAMATION);
      ImGui::SameLine();
      ImGui::TextWrapped("%s", msg.c_str());
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      const std::array<Utils::ModalButtonSpec, 3> buttons{{
          {
              .label = "Update Houses",
              .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
              .enabled_tooltip =
                  "Save town and update assigned houses to the new town ID",
          },
          {
              .label = "Keep Old IDs",
              .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral,
              .enabled_tooltip =
                  "Save town without changing existing house town IDs",
          },
          {
              .label = ICON_FA_XMARK " Cancel",
              .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
              .enabled_tooltip = "Return to Edit Town dialog (Esc)",
          },
      }};
      const int clicked = Utils::renderPatternAFooter(buttons, nullptr, 110.0f);
      const bool escCancelWarn = id_warning_escape_guard_.consumeEscapeIfSafe();
      if (clicked == 0) {
        commitSave(map, history, true, result);
        idWarningOpen_ = false;
        isOpen_ = false;
        id_warning_escape_guard_.reset();
      } else if (clicked == 1) {
        commitSave(map, history, false, result);
        idWarningOpen_ = false;
        isOpen_ = false;
        id_warning_escape_guard_.reset();
      } else if (clicked == 2 || escCancelWarn) {
        idWarningOpen_ = false;
        id_warning_escape_guard_.reset();
        escape_guard_.reset();
        shouldOpen_ = true; // Re-open edit dialog
      }
    }
  }
  ImGui::End();
}

void EditTownDialog::renderFormFields(
    const Domain::ChunkedMap &map, Brushes::BrushController *brushController,
    Core::ICanvasModeService *modeCoordinator, bool justOpened) {
  constexpr float kFieldWidth = 240.0f;
  if (!ImGui::BeginTable("##edit_town_tbl", 2,
                         ImGuiTableFlags_SizingFixedFit)) {
    return;
  }

  ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed, 95.0f);
  ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed,
                          kFieldWidth);

  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Name:");
  ImGui::TableNextColumn();
  ImGui::SetNextItemWidth(kFieldWidth);
  if (justOpened || ImGui::IsWindowAppearing()) {
    ImGui::SetKeyboardFocusHere();
  }
  ImGui::InputText("##town_name", nameBuf_.data(), nameBuf_.size());

  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("ID:");
  ImGui::TableNextColumn();
  ImGui::SetNextItemWidth(kFieldWidth);
  if (ImGui::InputText("##town_id", idBuf_.data(), idBuf_.size(),
                       ImGuiInputTextFlags_CharsDecimal)) {
    if (const auto parsed = parseTownId(idBuf_.data()); parsed.has_value()) {
      editId_ = *parsed;
    }
  }

  const int maxX =
      map.getWidth() > 0 ? static_cast<int>(map.getWidth()) : 65535;
  const int maxY =
      map.getHeight() > 0 ? static_cast<int>(map.getHeight()) : 65535;
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Temple XYZ:");
  ImGui::TableNextColumn();
  const float xyzW = (kFieldWidth - 8.0f) / 3.0f;
  ImGui::SetNextItemWidth(xyzW);
  if (ImGui::InputInt("##town_x", &editX_, 0, 0)) {
    editX_ = std::clamp(editX_, 1, maxX);
  }
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::SetNextItemWidth(xyzW);
  if (ImGui::InputInt("##town_y", &editY_, 0, 0)) {
    editY_ = std::clamp(editY_, 1, maxY);
  }
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::SetNextItemWidth(xyzW);
  if (ImGui::InputInt("##town_z", &editZ_, 0, 0)) {
    editZ_ = std::clamp(editZ_, static_cast<int>(Config::Map::MIN_FLOOR),
                        static_cast<int>(Config::Map::MAX_FLOOR));
  }

  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::TableNextColumn();
  const bool canPick = (brushController != nullptr && modeCoordinator != nullptr);
  ImGui::BeginDisabled(!canPick);
  if (ImGui::Button(ICON_FA_CROSSHAIRS " Pick from Map",
                    ImVec2(kFieldWidth, 0))) {
    startPickFromMap(brushController, modeCoordinator);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      canPick
          ? "Hide this dialog and click a ground tile to set temple coordinates"
          : "Map brush controller is unavailable for map picking",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::EndTable();
}

bool EditTownDialog::renderValidationStatus(
    const Domain::ChunkedMap &map, bool &outIdChanged,
    std::string &outDisabledReason) const {
  outDisabledReason.clear();
  const std::string_view trimmedName = MapEditor::Utils::trimAsciiWhitespace(nameBuf_.data());
  const int maxX =
      map.getWidth() > 0 ? static_cast<int>(map.getWidth()) : 65535;
  const int maxY =
      map.getHeight() > 0 ? static_cast<int>(map.getHeight()) : 65535;
  const auto parsedId = parseTownId(idBuf_.data());
  const bool idOutOfRange = !parsedId.has_value();
  const uint32_t newId = parsedId.value_or(0u);
  outIdChanged = !idOutOfRange && !isCreateMode_ && (newId != originalId_);
  const bool idTaken = !idOutOfRange && (isCreateMode_ || outIdChanged) &&
                       (map.getTown(newId) != nullptr);
  const bool posOutOfRange =
      (editX_ < 1 || editX_ > maxX || editY_ < 1 || editY_ > maxY ||
       editZ_ < Config::Map::MIN_FLOOR || editZ_ > Config::Map::MAX_FLOOR);

  if (trimmedName.empty()) {
    outDisabledReason = "Enter a town name";
    ImGui::TextColored(SemanticColors::DangerText(),
                       ICON_FA_TRIANGLE_EXCLAMATION " Town name is required.");
  } else if (idOutOfRange) {
    outDisabledReason = "Enter a valid positive Town ID";
    ImGui::TextColored(SemanticColors::DangerText(),
                       ICON_FA_TRIANGLE_EXCLAMATION
                       " Town ID must be a positive number.");
  } else if (idTaken) {
    outDisabledReason = std::format("Town ID {} is already in use", newId);
    ImGui::TextColored(SemanticColors::DangerText(),
                       ICON_FA_TRIANGLE_EXCLAMATION
                       " Town ID %u is already in use.",
                       newId);
  } else if (posOutOfRange) {
    outDisabledReason = std::format(
        "Temple XYZ must be within [1..{}, 1..{}, {}..{}]", maxX, maxY,
        static_cast<int>(Config::Map::MIN_FLOOR),
        static_cast<int>(Config::Map::MAX_FLOOR));
    ImGui::TextColored(
        SemanticColors::DangerText(),
        ICON_FA_TRIANGLE_EXCLAMATION
        " Temple XYZ must be within [1..%d, 1..%d, %d..%d].",
        maxX, maxY, static_cast<int>(Config::Map::MIN_FLOOR),
        static_cast<int>(Config::Map::MAX_FLOOR));
  }

  return !trimmedName.empty() && !idOutOfRange && !idTaken && !posOutOfRange;
}

void EditTownDialog::renderFooterButtons(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *history,
    bool canSave, bool idChanged, std::string_view disabledReason,
    bool justOpened, EditTownResult &result) {
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  const char *saveLbl =
      isCreateMode_ ? ICON_FA_PLUS " Create" : ICON_FA_FLOPPY_DISK " Save";
  const char *cancelLbl = ICON_FA_XMARK " Cancel";
  const float btnW = Utils::computeClusterButtonWidth({saveLbl, cancelLbl});
  const ImVec2 btnSize(btnW, ImGui::GetFrameHeight());
  Utils::alignRightCluster(2u, btnW);

  const bool pressedSave = Utils::renderAccentButton(
      saveLbl, SemanticColors::INFO, btnSize, !canSave);
  Utils::SetTooltipOnHover(
      canSave ? (isCreateMode_ ? std::string_view("Create town (Enter)")
                               : std::string_view("Save town changes (Enter)"))
              : (disabledReason.empty()
                     ? std::string_view("Fix validation errors before saving")
                     : disabledReason),
      ImGuiHoveredFlags_AllowWhenDisabled);

  const bool pressedEnter =
      canSave && !justOpened && !ImGui::IsWindowAppearing() &&
      !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
      ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
      (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
       ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
  if (pressedSave || pressedEnter) {
    if (idChanged && map->countHousesForTown(originalId_) > 0) {
      shouldOpenIdWarning_ = true;
      isOpen_ = false;
      escape_guard_.reset();
    } else {
      commitSave(map, history, false, result);
      isOpen_ = false;
      escape_guard_.reset();
    }
  }

  ImGui::SameLine();
  const bool escCancel = escape_guard_.consumeEscapeIfSafe();
  if (Utils::renderSubtleDismissButton(cancelLbl, btnSize) || escCancel) {
    isOpen_ = false;
    escape_guard_.reset();
  }
  Utils::SetTooltipOnHover("Discard changes (Esc)");
}

EditTownResult EditTownDialog::render(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *history,
    Brushes::BrushController *brushController,
    Core::ICanvasModeService *modeCoordinator) {
  EditTownResult result;
  if (idWarningOpen_ || shouldOpenIdWarning_) {
    renderIdChangeWarning(map, history, result);
    return result;
  }
  if (isPicking_) {
    const std::string_view townName =
        MapEditor::Utils::trimAsciiWhitespace(nameBuf_.data());
    const std::string prompt =
        townName.empty()
            ? std::string("Pick Temple Position: Click any ground tile "
                          "(Right-click or Esc to cancel)")
            : std::format(
                  "Pick Temple Position for '{}': Click any ground tile "
                  "(Right-click or Esc to cancel)",
                  townName);
    if (Widgets::renderPickModeBanner(Widgets::PickModeBannerOptions{
            .window_id = "##TownTemplePickBanner",
            .prompt = prompt,
            .modal_popup_open =
                ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId),
            .handle_escape_key = true,
        })) {
      if (modeCoordinator) {
        (void)modeCoordinator->cancelTownTempleMode();
      } else if (brushController) {
        if (auto *tb = brushController->getTownTempleBrush()) {
          tb->cancelPendingPick();
        }
      }
      if (isPicking_) {
        isPicking_ = false;
        shouldOpen_ = true;
      }
    }
    return result;
  }
  const bool justOpened = shouldOpen_;
  if (shouldOpen_) {
    shouldOpen_ = false;
    isOpen_ = true;
  }
  if (!isOpen_) {
    return result;
  }

  const char *title = isCreateMode_ ? kPopupCreateTitle : kPopupEditTitle;
  Utils::prepareCenteredDialogWindow(ImVec2(0.0f, 0.0f), justOpened,
                                     ImGuiCond_Appearing, ImGuiCond_Appearing);
  constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                      ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoResize;
  if (ImGui::Begin(title, nullptr, kFlags)) {
    if (!map || (!isCreateMode_ && !map->getTown(originalId_))) {
      isOpen_ = false;
      escape_guard_.reset();
      ImGui::End();
      return result;
    }

    {
      Typography::ScopedFont body_font(Typography::Role::Body);
      renderFormFields(*map, brushController, modeCoordinator, justOpened);
      bool idChanged = false;
      std::string disabledReason;
      const bool canSave =
          renderValidationStatus(*map, idChanged, disabledReason);
      renderFooterButtons(map, history, canSave, idChanged, disabledReason,
                          justOpened, result);
    }
  }
  ImGui::End();

  return result;
}

} // namespace MapEditor::UI
