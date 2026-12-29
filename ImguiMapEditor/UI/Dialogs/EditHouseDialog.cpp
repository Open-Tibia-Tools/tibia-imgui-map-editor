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

constexpr const char *kPopupTitle = "Edit House###EditHouseDialog";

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
  pendingCloseTitle_.clear();
  shouldOpen_ = true;
}

void EditHouseDialog::reset() {
  if (isOpen_) {
    pendingCloseTitle_ = kPopupTitle;
  }
  shouldOpen_ = false;
  isOpen_ = false;
  originalId_ = 0;
  nameBuf_[0] = '\0';
}

void EditHouseDialog::renderFormFields(const Domain::ChunkedMap &map) {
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
  if (ImGui::IsWindowAppearing()) {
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
          t->name.empty() ? std::format("Town {}", t->id) : t->name;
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

bool EditHouseDialog::renderValidationStatus(const Domain::ChunkedMap &map,
                                             uint32_t &outNewId,
                                             bool &outIdChanged) const {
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
  if (auto *house = map->getHouse(newId)) {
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
    bool canSave, uint32_t newId, bool idChanged, EditHouseResult &result) {
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  const ImGuiStyle &style = ImGui::GetStyle();
  constexpr const char *kSaveLbl = ICON_FA_FLOPPY_DISK " Save";
  constexpr const char *kCancelLbl = ICON_FA_XMARK " Cancel";
  const float btnW = std::max(
      96.0f, std::max(ImGui::CalcTextSize(kSaveLbl).x,
                      ImGui::CalcTextSize(kCancelLbl).x) +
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
  const bool pressedSave = ImGui::Button(kSaveLbl, btnSize);
  ImGui::PopStyleColor(4);
  ImGui::EndDisabled();

  const bool pressedEnter =
      canSave && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
      (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
       ImGui::IsKeyPressed(ImGuiKey_KeypadEnter));
  if (pressedSave || pressedEnter) {
    commitSave(map, history, newId, idChanged, result);
    ImGui::CloseCurrentPopup();
    isOpen_ = false;
  }

  ImGui::SameLine();
  if (ImGui::Button(kCancelLbl, btnSize) ||
      (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       ImGui::IsKeyPressed(ImGuiKey_Escape))) {
    ImGui::CloseCurrentPopup();
    isOpen_ = false;
  }
}

EditHouseResult EditHouseDialog::render(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *history) {
  EditHouseResult result;
  Utils::drainPendingPopupModalClose(pendingCloseTitle_);
  if (shouldOpen_) {
    ImGui::OpenPopup(kPopupTitle);
    shouldOpen_ = false;
    isOpen_ = true;
  }
  if (!isOpen_) {
    return result;
  }

  const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(380.0f, 0.0f), ImGuiCond_Appearing);

  if (ImGui::BeginPopupModal(kPopupTitle, nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoResize)) {
    if (!map || !map->getHouse(originalId_)) {
      ImGui::CloseCurrentPopup();
      isOpen_ = false;
      ImGui::EndPopup();
      return result;
    }

    renderFormFields(*map);
    uint32_t newId = originalId_;
    bool idChanged = false;
    const bool canSave = renderValidationStatus(*map, newId, idChanged);
    renderFooterButtons(map, history, canSave, newId, idChanged, result);

    ImGui::EndPopup();
  } else {
    isOpen_ = false;
  }

  return result;
}

} // namespace MapEditor::UI
