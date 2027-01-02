#include "UI/Dialogs/EditHouseDialog.h"

#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/StringCopy.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI {
namespace {

constexpr const char *kEditHousePopupTitle = "Edit House###EditHouseDialog";

} // namespace

void EditHouseDialog::open(const Domain::ChunkedMap &map, uint32_t houseId) {
  const auto *house = map.getHouse(houseId);
  if (!house) {
    return;
  }
  originalId_ = house->id;
  MapEditor::Utils::copyTruncate(nameBuf_, house->name);
  editId_ = static_cast<int>(house->id);
  editRent_ = static_cast<int>(house->rent);
  editTownId_ = static_cast<int>(house->town_id);
  editGuildhall_ = house->is_guildhall;
  editClientId_ = static_cast<int>(house->client_id);
  editBeds_ = static_cast<int>(house->beds);
  escape_guard_.reset();
  shouldOpen_ = true;
}

void EditHouseDialog::reset() {
  shouldOpen_ = false;
  isOpen_ = false;
  originalId_ = 0;
  nameBuf_[0] = '\0';
  escape_guard_.reset();
}

void EditHouseDialog::renderFormFields(const Domain::ChunkedMap &map,
                                       bool justOpened) {
  constexpr float kFieldWidth = 240.0f;
  if (!ImGui::BeginTable("##edit_house_tbl", 2,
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
  ImGui::InputText("##house_name", nameBuf_.data(), nameBuf_.size());

  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Town:");
  ImGui::TableNextColumn();
  std::string townPreview = "No Town";
  if (editTownId_ > 0) {
    if (const auto *t = map.getTown(static_cast<uint32_t>(editTownId_))) {
      townPreview = t->name.empty() ? std::format("Town {}", t->id) : t->name;
    } else {
      townPreview = std::format("Town {} (missing)", editTownId_);
    }
  }
  ImGui::SetNextItemWidth(kFieldWidth);
  if (ImGui::BeginCombo("##house_town", townPreview.c_str())) {
    if (ImGui::Selectable("No Town", editTownId_ == 0)) {
      editTownId_ = 0;
    }
    std::vector<const Domain::ChunkedMap::Town *> towns;
    for (const auto &t : map.getTowns()) {
      towns.push_back(&t);
    }
    std::sort(towns.begin(), towns.end(),
              [](const auto *a, const auto *b) { return a->id < b->id; });
    for (const auto *t : towns) {
      ImGui::PushID(static_cast<int>(t->id));
      const std::string lbl =
          t->name.empty() ? std::format("Town {}", t->id)
                          : Utils::escapeImGuiLabel(t->name);
      if (ImGui::Selectable(lbl.c_str(),
                            editTownId_ == static_cast<int>(t->id))) {
        editTownId_ = static_cast<int>(t->id);
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }

  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Rent (gp):");
  ImGui::TableNextColumn();
  ImGui::SetNextItemWidth(kFieldWidth);
  if (ImGui::InputInt("##house_rent", &editRent_, 100, 1000)) {
    editRent_ = std::max(0, editRent_);
  }

  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("ID:");
  ImGui::TableNextColumn();
  ImGui::SetNextItemWidth(kFieldWidth);
  if (ImGui::InputInt("##house_id", &editId_, 1, 10)) {
    editId_ = std::max(1, editId_);
  }

  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Client ID:");
  ImGui::TableNextColumn();
  ImGui::SetNextItemWidth(kFieldWidth * 0.45f);
  if (ImGui::InputInt("##house_cid", &editClientId_, 0, 0)) {
    editClientId_ = std::max(0, editClientId_);
  }
  ImGui::SameLine();
  ImGui::TextUnformatted("Beds:");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(-1.0f);
  if (ImGui::InputInt("##house_beds", &editBeds_, 0, 0)) {
    editBeds_ = std::clamp(editBeds_, -1, 999);
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Bed count (-1 = unset, 0+ = explicit XML count)");
  }

  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::TableNextColumn();
  ImGui::Checkbox("Guildhall", &editGuildhall_);

  ImGui::EndTable();
}

bool EditHouseDialog::renderValidationStatus(
    const Domain::ChunkedMap &map, uint32_t &outNewId, bool &outIdChanged,
    std::string_view &outDisabledReason) const {
  outNewId = static_cast<uint32_t>(std::max(1, editId_));
  outIdChanged = (outNewId != originalId_);
  const bool idTaken = outIdChanged && (map.getHouse(outNewId) != nullptr);
  const std::string_view trimmedName = MapEditor::Utils::trimAsciiWhitespace(nameBuf_.data());
  const bool nameEmpty = trimmedName.empty();

  bool duplicateName = false;
  if (!nameEmpty) {
    for (const auto &[hid, hptr] : map.getHouses()) {
      if (hptr && hid != originalId_ &&
          MapEditor::Utils::equalsIgnoreCaseAscii(hptr->name, trimmedName)) {
        duplicateName = true;
        break;
      }
    }
  }

  if (nameEmpty) {
    ImGui::TextColored(SemanticColors::DangerText(),
                       ICON_FA_TRIANGLE_EXCLAMATION
                       " House name cannot be empty.");
  }
  if (idTaken) {
    ImGui::TextColored(SemanticColors::DangerText(),
                       ICON_FA_TRIANGLE_EXCLAMATION
                       " House ID %u is already in use.",
                       outNewId);
  } else if (outIdChanged) {
    ImGui::TextColored(SemanticColors::WarningText(),
                       ICON_FA_CIRCLE_INFO
                       " Changing house ID updates all assigned tiles.");
  }
  if (duplicateName && !nameEmpty) {
    ImGui::TextColored(SemanticColors::WarningText(),
                       ICON_FA_TRIANGLE_EXCLAMATION
                       " Another house already uses this name.");
  }

  if (nameEmpty) {
    outDisabledReason = "Enter a house name";
  } else if (idTaken) {
    outDisabledReason = "House ID is already in use";
  } else {
    outDisabledReason = {};
  }
  return !idTaken && !nameEmpty;
}

void EditHouseDialog::commitSave(Domain::ChunkedMap *map,
                                 Domain::History::HistoryManager *history,
                                 uint32_t newId, bool idChanged,
                                 EditHouseResult &result) {
  const std::string trimmedName(MapEditor::Utils::trimAsciiWhitespace(nameBuf_.data()));
  if (history) {
    history->beginOperation("Edit house",
                            Domain::History::ActionType::Properties);
    history->recordHouseBefore(map, originalId_);
    if (idChanged) {
      history->recordHouseBefore(map, newId);
      for (const auto &pos : map->collectHouseTilePositions(originalId_)) {
        history->recordTileBefore(pos, map->getTile(pos));
      }
    }
  }
  if (idChanged) {
    map->changeHouseId(originalId_, newId);
  }
  if (auto *house = map->getMutableHouse(newId)) {
    house->name = trimmedName;
    house->rent = static_cast<uint32_t>(std::max(0, editRent_));
    house->town_id = static_cast<uint32_t>(std::max(0, editTownId_));
    house->is_guildhall = editGuildhall_;
    house->client_id = static_cast<uint32_t>(std::max(0, editClientId_));
    house->beds = static_cast<int32_t>(std::clamp(editBeds_, -1, 999));
    map->markChanged();
  }
  if (history) {
    history->endOperation(map);
  }
  result.saved = true;
  result.houseId = newId;
}

void EditHouseDialog::renderFooterButtons(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *history,
    bool canSave, std::string_view saveDisabledReason, uint32_t newId,
    bool idChanged, bool justOpened, EditHouseResult &result) {
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  const std::array<Utils::ModalButtonSpec, 2> buttons{{
      {
          .label = ICON_FA_FLOPPY_DISK " Save",
          .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
          .disabled = !canSave,
          .enabled_tooltip = "Save house changes (Enter)",
          .disabled_tooltip = saveDisabledReason,
      },
      {
          .label = ICON_FA_XMARK " Cancel",
          .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
          .enabled_tooltip = "Discard changes (Esc)",
      },
  }};
  const int clicked = Utils::renderPatternAFooter(buttons, nullptr, 96.0f);
  const bool escCancel = escape_guard_.consumeEscapeIfSafe();

  const bool pressedEnter =
      canSave && !justOpened && !ImGui::IsWindowAppearing() &&
      !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
      ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
      (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
       ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
  if (clicked == 0 || pressedEnter) {
    commitSave(map, history, newId, idChanged, result);
    isOpen_ = false;
    escape_guard_.reset();
  } else if (clicked == 1 || escCancel) {
    isOpen_ = false;
    escape_guard_.reset();
  }
}

EditHouseResult EditHouseDialog::render(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *history) {
  EditHouseResult result;
  const bool justOpened = shouldOpen_;
  if (shouldOpen_) {
    shouldOpen_ = false;
    isOpen_ = true;
  }
  if (!isOpen_) {
    return result;
  }

  const float dpi = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
  Utils::prepareCenteredDialogWindow(ImVec2(380.0f * dpi, 0.0f), justOpened,
                                     ImGuiCond_Appearing, ImGuiCond_Appearing);

  constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                      ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoResize;
  if (ImGui::Begin(kEditHousePopupTitle, nullptr, kFlags)) {
    if (!map || !map->getHouse(originalId_)) {
      isOpen_ = false;
      escape_guard_.reset();
      ImGui::End();
      return result;
    }

    renderFormFields(*map, justOpened);
    uint32_t newId = originalId_;
    bool idChanged = false;
    std::string_view saveDisabledReason{};
    const bool canSave =
        renderValidationStatus(*map, newId, idChanged, saveDisabledReason);
    renderFooterButtons(map, history, canSave, saveDisabledReason, newId,
                        idChanged, justOpened, result);
  }
  ImGui::End();

  return result;
}

} // namespace MapEditor::UI
