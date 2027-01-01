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

} // namespace

void SetOutfitDialog::open(const Domain::PreviewPlayerProfile &current,
                           ApplyCallback on_apply) {
  draft_profile_ = current;
  draft_profile_.outfit.lookItem = 0;
  draft_profile_.speed = std::clamp(draft_profile_.speed, 10, 1500);
  ::MapEditor::Utils::copyTruncate(nickname_buf_,
                                   draft_profile_.nickname.c_str());
  on_apply_ = std::move(on_apply);
  is_open_ = true;
  should_open_ = true;
  escape_guard_.reset();
  picker_.reset(draft_profile_.outfit.lookMount, 2);
  picker_.invalidateCatalog();
}

void SetOutfitDialog::close() {
  is_open_ = false;
  should_open_ = false;
  escape_guard_.reset();
  on_apply_ = nullptr;
}

void SetOutfitDialog::render(const Services::ClientDataService *client_data,
                             Services::SpriteManager *sprite_manager,
                             bool read_only) {
  if (!is_open_) {
    should_open_ = false;
    return;
  }
  if (!client_data) {
    if (!read_only) {
      close();
    }
    return;
  }

  Typography::ScopedFont body_font(Typography::Role::Body);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(1020.0f, 580.0f), ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(860.0f, 480.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));
  if (should_open_) {
    ImGui::SetNextWindowFocus();
    should_open_ = false;
  }

  bool window_open = is_open_;
  constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoCollapse |
                                      ImGuiWindowFlags_NoDocking |
                                      ImGuiWindowFlags_NoSavedSettings;
  if (ImGui::Begin(kModalId, &window_open, kFlags)) {
    if (!read_only) {
      const bool esc =
          escape_guard_.consumeEscapeIfSafe(ImGui::IsWindowAppearing());
      if (!window_open || esc) {
        close();
        ImGui::End();
        return;
      }
    }

    const float body_h = std::max(
        260.0f, ImGui::GetContentRegionAvail().y -
                    ImGui::GetFrameHeightWithSpacing() - 14.0f);
    const OutfitPickerContext ctx{
        .client_data = client_data,
        .sprite_manager = sprite_manager,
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
  }
  ImGui::End();

  if (!read_only && !window_open) {
    close();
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
  // Pattern A: [Apply] [OK] [Cancel] with identical sibling width and height.
  const std::array<Utils::ModalButtonSpec, 3> buttons{{
      {
          .label = ICON_FA_FLOPPY_DISK " Apply",
          .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral,
          .enabled_tooltip = "Apply player and outfit changes without closing",
      },
      {
          .label = ICON_FA_CHECK " OK",
          .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
          .enabled_tooltip = "Apply player and outfit changes and close",
      },
      {
          .label = ICON_FA_XMARK " Cancel",
          .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
          .enabled_tooltip = "Close without applying",
      },
  }};
  const int clicked = Utils::renderPatternAFooter(buttons, nullptr, 96.0f);
  if (clicked == 0 && on_apply_) {
    on_apply_(draft_profile_);
  } else if (clicked == 1) {
    if (on_apply_) {
      on_apply_(draft_profile_);
    }
    close();
  } else if (clicked == 2) {
    close();
  }
}

} // namespace MapEditor::UI
