#include "MapCompatibilityPopup.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <imgui.h>
#include <span>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void MapCompatibilityPopup::show(const MapCompatibilityResult &compat,
                                 const std::filesystem::path &map_path) {
  compat_info_ = compat;
  map_path_ = map_path;
  is_open_ = true;
  should_focus_ = true;
  escape_guard_.reset();
  result_ = Result::None;
}

MapCompatibilityPopup::Result MapCompatibilityPopup::consumeResult() {
  auto r = result_;
  result_ = Result::None;
  return r;
}

void MapCompatibilityPopup::render() {
  if (!is_open_)
    return;

  const bool focus_on_open = should_focus_;
  should_focus_ = false;

  Typography::ScopedFont body_font(Typography::Role::Body);

  const bool intent_mismatch = compat_info_.intent_mismatch;
  std::array<Utils::ModalButtonSpec, 3> footer_buttons{};
  size_t button_count = 0u;
  footer_buttons[button_count++] = Utils::ModalButtonSpec{
      .label = intent_mismatch ? ICON_FA_SLIDERS " Switch Client"
                               : ICON_FA_SLIDERS " Configure Client",
      .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
      .enabled_tooltip =
          intent_mismatch
              ? "Close all open maps and return to Startup to select a different client/intent"
              : "Open Client Configuration to configure or switch to a matching client",
  };
  if (!intent_mismatch) {
    footer_buttons[button_count++] = Utils::ModalButtonSpec{
        .label = ICON_FA_BOLT " Force Load",
        .emphasis = Utils::ModalButtonEmphasis::WarningAccent,
        .enabled_tooltip =
            "Load with the current client anyway. Mismatched item definitions "
            "may display missing or incorrect items.",
    };
  }
  footer_buttons[button_count++] = Utils::ModalButtonSpec{
      .label = ICON_FA_XMARK " Cancel",
      .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
      .enabled_tooltip = "Cancel loading this map (Esc)",
  };

  const std::span<const Utils::ModalButtonSpec> buttons_span(
      footer_buttons.data(), button_count);
  const float required_w =
      Utils::computePatternAFooterMinWidth(buttons_span, 120.0f);
  const float modal_w = std::max(540.0f, required_w);

  Utils::prepareCenteredDialogWindow(ImVec2(modal_w, 0.0f), focus_on_open,
                                     ImGuiCond_Appearing, ImGuiCond_Always);

  constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                      ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoResize;
  bool keep_open = true;
  if (ImGui::Begin("Map Compatibility Warning", &keep_open, kFlags)) {
    const auto spawnLabel = [](Domain::SpawnStorageMode mode) {
      return mode == Domain::SpawnStorageMode::SplitMonsterNpc
                 ? "Split (-monster.xml + -npc.xml)"
                 : "Unified (-spawn.xml)";
    };
    const auto zoneLabel = [](const std::string &id) {
      if (id.empty()) return std::string("None");
      if (id == Domain::ZoneSystems::kCanary) return std::string("Canary");
      if (id == Domain::ZoneSystems::kTfs) return std::string("TFS");
      return id;
    };

    ImGui::TextColored(SC::WarningText(), "%s %s", ICON_FA_TRIANGLE_EXCLAMATION,
                       intent_mismatch ? "Workspace Mapping Intent Mismatch"
                                       : "Version Mismatch");
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::TextWrapped("Map: %s",
                       MapEditor::Utils::fromUtf8Path(map_path_.filename()).c_str());
    if (intent_mismatch) {
      ImGui::Spacing();
      ImGui::TextWrapped("Active workspace - Spawn: %s | Zones: %s",
                         spawnLabel(compat_info_.expected_spawn_mode),
                         zoneLabel(compat_info_.expected_zone_system).c_str());
      ImGui::TextWrapped("Incoming map - Spawn: %s | Zones: %s",
                         spawnLabel(compat_info_.incoming_spawn_mode),
                         zoneLabel(compat_info_.incoming_zone_system).c_str());
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
      ImGui::TextWrapped("All open maps in the workspace must share compatible "
                         "spawn storage and zone system settings. Close all open "
                         "maps and switch client to change mapping intent.");
    } else {
      ImGui::Text("Map requires: Items %u.%u", compat_info_.map_items_major,
                  compat_info_.map_items_minor);
      ImGui::Spacing();
      ImGui::Text("Loaded client: %u", compat_info_.client_version);
      ImGui::Text("Client provides: Items %u.%u", compat_info_.client_items_major,
                  compat_info_.client_items_minor);
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();
      ImGui::TextWrapped("This map was created for a different client version. "
                         "Loading it with the current client may cause items "
                         "to display incorrectly or be missing.");
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    float footer_min_w = 0.0f;
    const int clicked =
        Utils::renderPatternAFooter(buttons_span, &footer_min_w, 120.0f);
    const bool esc_cancel = escape_guard_.consumeEscapeIfSafe();
    if (clicked == 0) {
      result_ = Result::LoadWithNewClient;
      is_open_ = false;
      escape_guard_.reset();
    } else if (!intent_mismatch && clicked == 1) {
      result_ = Result::ForceLoad;
      is_open_ = false;
      escape_guard_.reset();
    } else if (clicked == static_cast<int>(button_count) - 1 || esc_cancel) {
      result_ = Result::Cancel;
      is_open_ = false;
      escape_guard_.reset();
    }
  }
  ImGui::End();

  // Handle close via titlebar X button (never when a system popup is active)
  if (is_open_ && !keep_open &&
      !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
    is_open_ = false;
    escape_guard_.reset();
    if (result_ == Result::None) {
      result_ = Result::Cancel;
    }
  }
}

} // namespace UI
} // namespace MapEditor
