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
#include "Utils/AsciiStringUtils.h"
#include "Utils/StringCopy.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <imgui.h>
#include <limits>
#include <string>
#include <string_view>

namespace MapEditor::UI {
namespace {

constexpr const char *kPopupCreateTitle = "Add Town###EditTownDialog";
constexpr const char *kPopupEditTitle = "Edit Town###EditTownDialog";
constexpr const char *kIdWarnPopupTitle = "Town ID Changed###TownIdWarnDialog";

void formatTownIdBuffer(char (&buf)[32], uint32_t id) noexcept {
  const auto res = std::format_to_n(buf, sizeof(buf) - 1, "{}", id);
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

void EditTownDialog::openCreate(const Domain::ChunkedMap &map) {
  isCreateMode_ = true;
  originalId_ = 0;
  nameBuf_[0] = '\0';
  editId_ = resolveInitialNewTownId(map);
  formatTownIdBuffer(idBuf_, editId_);
  const int maxX = map.getWidth() > 0 ? static_cast<int>(map.getWidth()) : 65535;
  const int maxY = map.getHeight() > 0 ? static_cast<int>(map.getHeight()) : 65535;
  editX_ = std::clamp(std::max(1, static_cast<int>(map.getWidth()) / 2), 1, maxX);
  editY_ = std::clamp(std::max(1, static_cast<int>(map.getHeight()) / 2), 1, maxY);
  editZ_ = Config::Map::GROUND_LAYER;
  ++pickGeneration_;
  pendingCloseTitle_.clear();
  isPicking_ = false;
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
  editId_ = town->id;
  formatTownIdBuffer(idBuf_, editId_);
  editX_ = town->temple_position.x;
  editY_ = town->temple_position.y;
  editZ_ = town->temple_position.z;
  ++pickGeneration_;
  pendingCloseTitle_.clear();
  isPicking_ = false;
  shouldOpen_ = true;
}

void EditTownDialog::startPickFromMap(
    Brushes::BrushController *brushController,
    const std::function<void(int, const std::string &)> &onNotify,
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
    if (onNotify) {
      onNotify(0, "Click a ground tile on the map to pick temple position (Esc/Right-click to cancel).");
    }
  }
}

void EditTownDialog::reset(Brushes::BrushController *brushController,
                           Core::ICanvasModeService *modeCoordinator) {
  ++pickGeneration_;
  if (idWarningOpen_) {
    pendingCloseIdWarningTitle_ = kIdWarnPopupTitle;
  } else if (isOpen_) {
    pendingCloseTitle_ = isCreateMode_ ? kPopupCreateTitle : kPopupEditTitle;
  }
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
}

void EditTownDialog::commitSave(Domain::ChunkedMap *map,
                                Domain::History::HistoryManager *history,
                                bool updateHouses, EditTownResult &result) {
  if (!map) {
    return;
  }
  const std::string trimmedName(MapEditor::Utils::trimAsciiWhitespace(nameBuf_));
  const auto parsedId = parseTownId(idBuf_);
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
  if (shouldOpenIdWarning_) {
    ImGui::OpenPopup(kIdWarnPopupTitle);
    shouldOpenIdWarning_ = false;
    idWarningOpen_ = true;
  }
  if (!idWarningOpen_) {
    return;
  }
  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ImGui::BeginPopupModal(kIdWarnPopupTitle, nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoResize)) {
    {
      Typography::ScopedFont body_font(Typography::Role::Body);
      const size_t houseCount = map ? map->countHousesForTown(originalId_) : 0;
      const uint32_t newId = parseTownId(idBuf_).value_or(editId_);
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

      const char *updLbl = "Update Houses";
      const char *keepLbl = "Keep Old IDs";
      const char *cancelLbl = ICON_FA_XMARK " Cancel";
      const ImGuiStyle &style = ImGui::GetStyle();
      const float btnW = std::max(
          110.0f,
          std::max({ImGui::CalcTextSize(updLbl).x,
                    ImGui::CalcTextSize(keepLbl).x,
                    ImGui::CalcTextSize(cancelLbl).x}) +
              style.FramePadding.x * 2.0f + 12.0f);
      const float btnH = ImGui::GetFrameHeight();
      const ImVec2 btnSize(btnW, btnH);
      const float totalW = btnW * 3.0f + style.ItemSpacing.x * 2.0f;
      ImGui::SetCursorPosX(
          ImGui::GetCursorPosX() +
          std::max(0.0f, ImGui::GetContentRegionAvail().x - totalW));

      const ImVec4 accent = SemanticColors::INFO;
      ImGui::PushStyleColor(ImGuiCol_Button, accent);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SemanticColors::Lighten(accent));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, SemanticColors::Darken(accent));
      ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::AccentButtonText(accent));
      if (ImGui::Button(updLbl, btnSize)) {
        commitSave(map, history, true, result);
        idWarningOpen_ = false;
        isOpen_ = false;
        ImGui::CloseCurrentPopup();
      }
      ImGui::PopStyleColor(4);

      ImGui::SameLine();
      if (ImGui::Button(keepLbl, btnSize)) {
        commitSave(map, history, false, result);
        idWarningOpen_ = false;
        isOpen_ = false;
        ImGui::CloseCurrentPopup();
      }

      ImGui::SameLine();
      if (ImGui::Button(cancelLbl, btnSize) ||
          (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
           ImGui::IsKeyPressed(ImGuiKey_Escape))) {
        idWarningOpen_ = false;
        shouldOpen_ = true; // Re-open edit modal
        ImGui::CloseCurrentPopup();
      }
    }
    ImGui::EndPopup();
  } else {
    idWarningOpen_ = false;
  }
}

void EditTownDialog::renderFormFields(
    const Domain::ChunkedMap &map, Brushes::BrushController *brushController,
    const std::function<void(int, const std::string &)> &onNotify,
    Core::ICanvasModeService *modeCoordinator) {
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
  if (ImGui::IsWindowAppearing()) {
    ImGui::SetKeyboardFocusHere();
  }
  ImGui::InputText("##town_name", nameBuf_, sizeof(nameBuf_));

  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("ID:");
  ImGui::TableNextColumn();
  ImGui::SetNextItemWidth(kFieldWidth);
  if (ImGui::InputText("##town_id", idBuf_, sizeof(idBuf_),
                       ImGuiInputTextFlags_CharsDecimal)) {
    if (const auto parsed = parseTownId(idBuf_); parsed.has_value()) {
      editId_ = *parsed;
    }
  }
  Utils::SetTooltipOnHover("Unsigned 32-bit Town ID (1 - 4294967295)");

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
  ImGui::BeginDisabled(!brushController || !modeCoordinator);
  if (ImGui::Button(ICON_FA_CROSSHAIRS " Pick from Map",
                    ImVec2(kFieldWidth, 0))) {
    ImGui::CloseCurrentPopup();
    startPickFromMap(brushController, onNotify, modeCoordinator);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(
        "Hide this dialog and click a ground tile to set temple coordinates");
  }

  ImGui::EndTable();
}

bool EditTownDialog::renderValidationStatus(const Domain::ChunkedMap &map,
                                            bool &outIdChanged) const {
  const std::string_view trimmedName = MapEditor::Utils::trimAsciiWhitespace(nameBuf_);
  const int maxX =
      map.getWidth() > 0 ? static_cast<int>(map.getWidth()) : 65535;
  const int maxY =
      map.getHeight() > 0 ? static_cast<int>(map.getHeight()) : 65535;
  const auto parsedId = parseTownId(idBuf_);
  const bool idOutOfRange = !parsedId.has_value();
  const uint32_t newId = parsedId.value_or(0u);
  outIdChanged = !idOutOfRange && !isCreateMode_ && (newId != originalId_);
  const bool idTaken = !idOutOfRange && (isCreateMode_ || outIdChanged) &&
                       (map.getTown(newId) != nullptr);
  const bool posOutOfRange =
      (editX_ < 1 || editX_ > maxX || editY_ < 1 || editY_ > maxY ||
       editZ_ < Config::Map::MIN_FLOOR || editZ_ > Config::Map::MAX_FLOOR);

  if (trimmedName.empty()) {
    ImGui::TextColored(SemanticColors::DangerText(),
                       ICON_FA_TRIANGLE_EXCLAMATION " Town name is required.");
  } else if (idOutOfRange) {
    ImGui::TextColored(SemanticColors::DangerText(),
                       ICON_FA_TRIANGLE_EXCLAMATION
                       " Town ID must be between 1 and 4294967295.");
  } else if (idTaken) {
    ImGui::TextColored(SemanticColors::DangerText(),
                       ICON_FA_TRIANGLE_EXCLAMATION
                       " Town ID %u is already in use.",
                       newId);
  } else if (posOutOfRange) {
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
    bool canSave, bool idChanged, EditTownResult &result) {
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  const char *saveLbl =
      isCreateMode_ ? ICON_FA_PLUS " Create" : ICON_FA_FLOPPY_DISK " Save";
  const char *cancelLbl = ICON_FA_XMARK " Cancel";
  const ImGuiStyle &style = ImGui::GetStyle();
  const float btnW = std::max(
      96.0f, std::max(ImGui::CalcTextSize(saveLbl).x,
                      ImGui::CalcTextSize(cancelLbl).x) +
                 style.FramePadding.x * 2.0f + 16.0f);
  const ImVec2 btnSize(btnW, ImGui::GetFrameHeight());
  const float totalW = btnW * 2.0f + style.ItemSpacing.x;
  ImGui::SetCursorPosX(
      ImGui::GetCursorPosX() +
      std::max(0.0f, ImGui::GetContentRegionAvail().x - totalW));

  const ImVec4 accent = SemanticColors::INFO;
  ImGui::BeginDisabled(!canSave);
  ImGui::PushStyleColor(ImGuiCol_Button, accent);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                        SemanticColors::Lighten(accent));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SemanticColors::Darken(accent));
  ImGui::PushStyleColor(ImGuiCol_Text,
                        SemanticColors::AccentButtonText(accent));
  const bool pressedSave = ImGui::Button(saveLbl, btnSize);
  ImGui::PopStyleColor(4);
  ImGui::EndDisabled();

  const bool pressedEnter =
      canSave && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
      (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
       ImGui::IsKeyPressed(ImGuiKey_KeypadEnter));
  if (pressedSave || pressedEnter) {
    if (idChanged && map->countHousesForTown(originalId_) > 0) {
      shouldOpenIdWarning_ = true;
      isOpen_ = false;
      ImGui::CloseCurrentPopup();
    } else {
      commitSave(map, history, false, result);
      ImGui::CloseCurrentPopup();
      isOpen_ = false;
    }
  }

  ImGui::SameLine();
  if (ImGui::Button(cancelLbl, btnSize) ||
      (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       ImGui::IsKeyPressed(ImGuiKey_Escape))) {
    ImGui::CloseCurrentPopup();
    isOpen_ = false;
  }
}

EditTownResult EditTownDialog::render(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *history,
    Brushes::BrushController *brushController,
    const std::function<void(int, const std::string &)> &onNotify,
    Core::ICanvasModeService *modeCoordinator) {
  EditTownResult result;
  Utils::drainPendingPopupModalClose(pendingCloseIdWarningTitle_);
  Utils::drainPendingPopupModalClose(pendingCloseTitle_);
  if (idWarningOpen_ || shouldOpenIdWarning_) {
    renderIdChangeWarning(map, history, result);
    return result;
  }
  if (isPicking_) {
    return result;
  }
  if (shouldOpen_) {
    ImGui::OpenPopup(isCreateMode_ ? kPopupCreateTitle : kPopupEditTitle);
    shouldOpen_ = false;
    isOpen_ = true;
  }
  if (!isOpen_) {
    return result;
  }

  const char *title = isCreateMode_ ? kPopupCreateTitle : kPopupEditTitle;
  const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ImGui::BeginPopupModal(title, nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoResize)) {
    if (!map || (!isCreateMode_ && !map->getTown(originalId_))) {
      ImGui::CloseCurrentPopup();
      isOpen_ = false;
      ImGui::EndPopup();
      return result;
    }

    {
      Typography::ScopedFont body_font(Typography::Role::Body);
      renderFormFields(*map, brushController, onNotify, modeCoordinator);
      bool idChanged = false;
      const bool canSave = renderValidationStatus(*map, idChanged);
      renderFooterButtons(map, history, canSave, idChanged, result);
    }

    ImGui::EndPopup();
  } else if (!isPicking_ && !shouldOpenIdWarning_) {
    isOpen_ = false;
  }

  return result;
}

} // namespace MapEditor::UI
