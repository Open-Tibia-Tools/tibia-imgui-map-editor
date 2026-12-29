#include "UI/Dialogs/SetOutfitDialog.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/StringCopy.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdint>
#include <imgui.h>
#include <utility>

namespace MapEditor::UI {
namespace {

constexpr const char *kModalId = "Player & Outfit###SetOutfitModal";

struct SpeedPreset {
  const char *label;
  int32_t speed;
};

constexpr std::array<SpeedPreset, 6> kSpeedPresets = {{
    {"Lvl 1 (220)", 220},
    {"Lvl 50 (318)", 318},
    {"Lvl 100 (418)", 418},
    {"Lvl 200 (618)", 618},
    {"Haste (650)", 650},
    {"GM (1000)", 1000},
}};

class ScopedAccentBtn {
public:
  explicit ScopedAccentBtn(const ImVec4 &accent) {
    ImGui::PushStyleColor(ImGuiCol_Button, accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          SemanticColors::Lighten(accent));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                          SemanticColors::Darken(accent));
    ImGui::PushStyleColor(ImGuiCol_Text,
                          SemanticColors::AccentButtonText(accent));
  }
  ~ScopedAccentBtn() { ImGui::PopStyleColor(4); }
  ScopedAccentBtn(const ScopedAccentBtn &) = delete;
  ScopedAccentBtn &operator=(const ScopedAccentBtn &) = delete;
};

} // namespace

void SetOutfitDialog::open(const Domain::PreviewPlayerProfile &current,
                           Services::ClientDataService *client_data,
                           Services::SpriteManager *sprite_manager,
                           ApplyCallback on_apply) {
  draft_profile_ = current;
  draft_profile_.outfit.lookItem = 0;
  draft_profile_.speed = std::clamp(draft_profile_.speed, 10, 1500);
  ::MapEditor::Utils::copyTruncate(nickname_buf_,
                                   draft_profile_.nickname.c_str());
  client_data_ = client_data;
  sprite_manager_ = sprite_manager;
  on_apply_ = std::move(on_apply);
  is_open_ = true;
  should_open_ = true;
  picker_.reset(draft_profile_.outfit.lookMount, 2);
  picker_.invalidateCatalog();
}

void SetOutfitDialog::close() {
  is_open_ = false;
  should_open_ = false;
}

void SetOutfitDialog::render() {
  if (should_open_) {
    ImGui::OpenPopup(kModalId);
    should_open_ = false;
  }
  if (!is_open_) {
    return;
  }

  Typography::ScopedFont body_font(Typography::Role::Body);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(1020.0f, 580.0f), ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(860.0f, 480.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));

  bool popup_open = is_open_;
  if (ImGui::BeginPopupModal(kModalId, &popup_open,
                             ImGuiWindowFlags_NoCollapse)) {
    const bool esc =
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape);
    if (!popup_open || esc) {
      close();
      ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
      return;
    }

    const float body_h = std::max(
        260.0f, ImGui::GetContentRegionAvail().y -
                    ImGui::GetFrameHeightWithSpacing() - 14.0f);
    const OutfitPickerContext ctx{
        .client_data = client_data_,
        .sprite_manager = sprite_manager_,
        .app_settings = app_settings_,
    };
    const StandardOutfitPickerOptions opts{
        .body_height = body_h,
        .preview_column_width = 206.0f,
        .min_middle_column_width = 380.0f,
        .show_mount_controls = true,
        .show_addons = true,
        .show_browser = true,
        .allow_randomize = true,
        .extra_middle_content = [this]() { renderPlayerSettingsSection(); },
        .id_scope = "SetOutfitModalPicker",
    };
    (void)picker_.renderStandard(draft_profile_.outfit, ctx, opts);
    renderFooter();
    ImGui::EndPopup();
  } else {
    is_open_ = popup_open;
  }
}

void SetOutfitDialog::renderPlayerSettingsSection() {
  ImGui::TextColored(SemanticColors::HeaderText(), "Player Settings");
  ImGui::Spacing();

  const float input_w =
      std::max(140.0f, ImGui::GetContentRegionAvail().x - 132.0f);
  ImGui::SetNextItemWidth(input_w);
  if (ImGui::InputText("Nickname", nickname_buf_.data(), nickname_buf_.size())) {
    draft_profile_.nickname = nickname_buf_.data();
  }

  const char *cur_speed_label = "Custom";
  for (const auto &preset : kSpeedPresets) {
    if (draft_profile_.speed == preset.speed) {
      cur_speed_label = preset.label;
      break;
    }
  }
  ImGui::SetNextItemWidth(input_w);
  if (ImGui::BeginCombo("Speed Preset", cur_speed_label)) {
    for (size_t i = 0; i < kSpeedPresets.size(); ++i) {
      const bool selected = (draft_profile_.speed == kSpeedPresets[i].speed);
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(kSpeedPresets[i].label, selected)) {
        draft_profile_.speed = kSpeedPresets[i].speed;
      }
      if (selected) {
        ImGui::SetItemDefaultFocus();
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }

  int speed_val = draft_profile_.speed;
  ImGui::SetNextItemWidth(input_w);
  if (ImGui::InputInt("Speed (10-1500)", &speed_val, 10, 50)) {
    draft_profile_.speed = std::clamp(speed_val, 10, 1500);
  }
  ImGui::Spacing();
  ImGui::Checkbox("Show Nameplate", &draft_profile_.show_nameplate);
  ImGui::SameLine();
  ImGui::Checkbox("Show HP/Mana Bars", &draft_profile_.show_bars);
}

void SetOutfitDialog::renderFooter() {
  ImGui::Separator();
  ImGui::Spacing();
  const float fp = ImGui::GetStyle().FramePadding.x * 2.0f;
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  const float frame_h = ImGui::GetFrameHeight();
  const char *apply_lbl = ICON_FA_FLOPPY_DISK " Apply";
  const char *ok_lbl = ICON_FA_CHECK " OK";
  const char *cancel_lbl = ICON_FA_XMARK " Cancel";
  auto calcW = [&](const char *txt) {
    return ImGui::CalcTextSize(txt).x + fp + 12.0f;
  };
  const float btn_w =
      std::max({calcW(apply_lbl), calcW(ok_lbl), calcW(cancel_lbl), 96.0f});
  ImGui::SetCursorPosX(
      std::max(ImGui::GetCursorPosX(),
               ImGui::GetWindowContentRegionMax().x -
                   (btn_w * 3.0f + sp * 2.0f)));

  // Pattern A: [Apply] [OK] [Cancel] with identical sibling width and height.
  if (ImGui::Button(apply_lbl, ImVec2(btn_w, frame_h)) && on_apply_) {
    on_apply_(draft_profile_);
  }
  Utils::SetTooltipOnHover("Apply player and outfit changes without closing");
  ImGui::SameLine();
  {
    ScopedAccentBtn accent(SemanticColors::INFO);
    if (ImGui::Button(ok_lbl, ImVec2(btn_w, frame_h))) {
      if (on_apply_) {
        on_apply_(draft_profile_);
      }
      close();
      ImGui::CloseCurrentPopup();
    }
  }
  Utils::SetTooltipOnHover("Apply player and outfit changes and close");
  ImGui::SameLine();
  if (ImGui::Button(cancel_lbl, ImVec2(btn_w, frame_h))) {
    close();
    ImGui::CloseCurrentPopup();
  }
  Utils::SetTooltipOnHover("Close without applying");
}

} // namespace MapEditor::UI
