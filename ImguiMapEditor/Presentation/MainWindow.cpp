#include "MainWindow.h"

#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/OtbmVersion.h"
#include "Domain/SelectionSettings.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/ClipboardService.h"
#include "Services/Map/MapParityTypes.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
#include <spdlog/spdlog.h>
#include <string_view>

namespace MapEditor::Presentation {

namespace SC = SemanticColors;

namespace {

ImVec4 computeTabColor(bool is_modified, bool is_active) {
  if (is_modified) {
    if (is_active) {
      const float t = (std::sin(static_cast<float>(ImGui::GetTime()) * 5.0f) *
                       0.5f) +
                      0.5f;
      const ImVec4 color_green(SC::SAVED.x, SC::SAVED.y, SC::SAVED.z, 0.7f);
      const ImVec4 color_yellow(SC::MODIFIED.x, SC::MODIFIED.y, SC::MODIFIED.z,
                                0.7f);
      return ImVec4(color_green.x + (color_yellow.x - color_green.x) * t,
                    color_green.y + (color_yellow.y - color_green.y) * t,
                    color_green.z + (color_yellow.z - color_green.z) * t, 0.7f);
    }
    return ImVec4(SC::GOLD.x, SC::GOLD.y, SC::GOLD.z, 0.7f);
  }
  return ImVec4(SC::SAVED.x, SC::SAVED.y, SC::SAVED.z, 0.7f);
}

[[nodiscard]] float calcPillWidth(const char *display_text,
                                  float pad_x) noexcept {
  return ImGui::CalcTextSize(display_text, nullptr, true).x + pad_x * 2.0f;
}

[[nodiscard]] bool renderStatusPillButton(const char *label,
                                          const ImVec4 &accent,
                                          const ImVec4 &text_color,
                                          float pad_x) {
  const ImVec4 bg = SC::BadgeBg(accent);
  const ImVec4 border(accent.x, accent.y, accent.z, 0.55f);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(pad_x, 2.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  ImGui::PushStyleColor(ImGuiCol_Button, bg);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(bg, 0.09f));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(bg, 0.05f));
  ImGui::PushStyleColor(ImGuiCol_Border, border);
  ImGui::PushStyleColor(ImGuiCol_Text, text_color);
  const bool clicked = ImGui::Button(label);
  ImGui::PopStyleColor(5);
  ImGui::PopStyleVar(3);
  return clicked;
}

} // namespace

MainWindow::MainWindow(Services::ViewSettings &view_settings,
                       UI::MapPanel &map_panel,
                       UI::IngameBoxWindow &ingame_box_window,
                       MenuBar &menu_bar, AppLogic::MapTabManager *tab_manager)
    : view_settings_(view_settings), map_panel_(map_panel),
      ingame_box_window_(ingame_box_window), menu_bar_(menu_bar),
      tab_manager_(tab_manager) {}

ActiveMapStatusPill MainWindow::buildActiveMapStatusPill(
    const Domain::ChunkedMap *map, const Services::ParityScanReport *report,
    const Domain::ClientVersion *client) {
  ActiveMapStatusPill pill;
  if (!map) {
    return pill;
  }

  const auto &profile = map->getFormatProfile();
  const auto &ver = map->getVersion();
  const std::string_view family =
      Domain::serverFamilyDisplayName(profile.server_family);

  if (profile.container_format == Domain::MapContainerFormat::Sec) {
    pill.format_label = std::format("{} | SEC", family);
  } else {
    pill.format_label = std::format(
        "{} | OTBM v{}", family,
        Domain::toDisplayOtbmVersion(profile.otbm_version));
  }

  pill.is_gzip = profile.compress_gzip;
  pill.has_attr_map =
      (profile.server_family == Domain::ServerFamily::Canary) &&
      profile.use_attribute_map;

  std::string tip;
  if (client && !client->getName().empty()) {
    tip = std::format("{} ({})", family, client->getName());
  } else {
    tip = std::string(family);
  }
  if (profile.container_format == Domain::MapContainerFormat::Sec) {
    tip += " | SEC";
  } else {
    tip += std::format(" | OTBM v{} | Items {}.{}",
                       Domain::toDisplayOtbmVersion(profile.otbm_version),
                       ver.items_major_version, ver.items_minor_version);
  }
  tip += profile.usesSplitSpawns() ? " | Split Spawns" : " | Unified Spawns";
  if (profile.hasZones()) {
    tip += std::format(" | Zones: {}", profile.zone_system_id);
  } else {
    tip += " | No Zones";
  }
  if (pill.has_attr_map) {
    tip += " | AttrMap 128";
  }
  tip += pill.is_gzip ? " | GZIP" : " | Uncompressed";
  tip += "\nClick to open Map Properties";
  pill.format_tooltip = std::move(tip);

  if (report) {
    pill.error_count = report->error_count;
    pill.warning_count = report->warning_count;
  }
  pill.visible = true;
  return pill;
}

void MainWindow::renderActiveMapStatusPills() {
  if (!status_pill_.visible) {
    return;
  }

  UI::Typography::ScopedFont small_font(UI::Typography::Role::Small);

  constexpr float kPillPadX = 8.0f;
  constexpr float kPillGap = 6.0f;

  std::array<char, 128> format_btn_buf{};
  const auto fmt_res = std::format_to_n(
      format_btn_buf.data(), format_btn_buf.size() - 1,
      ICON_FA_SERVER " {}##MapStatusFormatPill",
      status_pill_.format_label.empty()
          ? std::string_view("Format")
          : std::string_view(status_pill_.format_label));
  *fmt_res.out = '\0';

  constexpr const char *kGzipLabel =
      ICON_FA_FILE_ZIPPER " GZIP##MapStatusGzipPill";
  constexpr const char *kAttrMapLabel = "AttrMap##MapStatusAttrMapPill";

  const size_t alert_total =
      status_pill_.error_count + status_pill_.warning_count;
  std::array<char, 64> parity_btn_buf{};
  if (alert_total > 0u) {
    const auto p_res = std::format_to_n(
        parity_btn_buf.data(), parity_btn_buf.size() - 1,
        ICON_FA_TRIANGLE_EXCLAMATION " {}##MapStatusParityPill", alert_total);
    *p_res.out = '\0';
  } else {
    const auto p_res = std::format_to_n(
        parity_btn_buf.data(), parity_btn_buf.size() - 1,
        ICON_FA_CIRCLE_CHECK " 0##MapStatusParityPill");
    *p_res.out = '\0';
  }

  float total_w = calcPillWidth(format_btn_buf.data(), kPillPadX) + kPillGap +
                  calcPillWidth(parity_btn_buf.data(), kPillPadX);
  if (status_pill_.is_gzip) {
    total_w += calcPillWidth(kGzipLabel, kPillPadX) + kPillGap;
  }
  if (status_pill_.has_attr_map) {
    total_w += calcPillWidth(kAttrMapLabel, kPillPadX) + kPillGap;
  }

  // Right-align on the same toolbar row when space allows; wrap cleanly if narrow.
  ImGui::SameLine(0.0f, 12.0f);
  const float avail_x = ImGui::GetContentRegionAvail().x;
  if (avail_x >= total_w) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail_x - total_w));
  } else {
    ImGui::NewLine();
  }

  if (renderStatusPillButton(format_btn_buf.data(), SC::INFO, SC::InfoText(),
                             kPillPadX) &&
      on_open_map_properties_) {
    on_open_map_properties_();
  }
  if (!status_pill_.format_tooltip.empty()) {
    UI::Utils::SetTooltipOnHover(status_pill_.format_tooltip);
  } else {
    UI::Utils::SetTooltipOnHover("Click to open Map Properties");
  }

  if (status_pill_.is_gzip) {
    ImGui::SameLine(0.0f, kPillGap);
    if (renderStatusPillButton(kGzipLabel, SC::INFO, SC::BadgeMutedText(),
                               kPillPadX) &&
        on_open_map_properties_) {
      on_open_map_properties_();
    }
    UI::Utils::SetTooltipOnHover(
        "GZIP OTBM compression enabled - Click to open Map Properties");
  }

  if (status_pill_.has_attr_map) {
    ImGui::SameLine(0.0f, kPillGap);
    if (renderStatusPillButton(kAttrMapLabel, SC::INFO, SC::BadgeMutedText(),
                               kPillPadX) &&
        on_open_map_properties_) {
      on_open_map_properties_();
    }
    UI::Utils::SetTooltipOnHover(
        "Canary AttributeMap (128) enabled - Click to open Map Properties");
  }

  ImGui::SameLine(0.0f, kPillGap);
  const ImVec4 parity_accent =
      status_pill_.error_count > 0u
          ? SC::DANGER
          : (status_pill_.warning_count > 0u ? SC::WARNING : SC::SAVED);
  const ImVec4 parity_text =
      status_pill_.error_count > 0u
          ? SC::DangerText()
          : (status_pill_.warning_count > 0u ? SC::WarningText()
                                             : SC::SuccessText());
  if (renderStatusPillButton(parity_btn_buf.data(), parity_accent, parity_text,
                             kPillPadX) &&
      on_open_parity_validator_) {
    on_open_parity_validator_();
  }

  std::array<char, 128> parity_tip_buf{};
  const auto tip_res = std::format_to_n(
      parity_tip_buf.data(), parity_tip_buf.size() - 1,
      "Errors: {} | Warnings: {} - Click to open Map Parity Validator",
      status_pill_.error_count, status_pill_.warning_count);
  *tip_res.out = '\0';
  UI::Utils::SetTooltipOnHover(parity_tip_buf.data());
}

void MainWindow::renderLightingToolbar() {
  ImGui::Checkbox("Enable Lighting", &view_settings_.map_lighting_enabled);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(90.0f);
  if (ImGui::SliderInt("##srv_int", &view_settings_.map_server_light_intensity,
                       0, 255)) {
    view_settings_.map_ambient_light = view_settings_.map_server_light_intensity;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Server World Light Intensity (0-255)");
  }
  ImGui::SameLine();
  UI::renderLightColorSwatchButton(
      "##map_light_color", "##map_light_color_popup",
      view_settings_.map_server_light_color, ImGui::GetFrameHeight());
  ImGui::SameLine();
  ImGui::SetNextItemWidth(80.0f);
  ImGui::SliderInt("##cli_amb", &view_settings_.map_client_ambient_percent, 0,
                   100, "%d%%");
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Client Ambient Floor (%%): underground ignores server "
                      "light; slider raises minimum ambient.");
  }
  renderActiveMapStatusPills();
  ImGui::Separator();
}

bool MainWindow::renderMapTab(int tab_index, AppLogic::EditorSession &session,
                              Rendering::RenderingManager *rendering_manager,
                              Rendering::MapRenderer *map_renderer,
                              const Rendering::AnimationTicks *anim_ticks,
                              UI::MapContextAction &out_context_action) {
  std::array<char, 128> window_name_buf{};
  const auto name_res = std::format_to_n(
      window_name_buf.data(), window_name_buf.size() - 1, "{}###MapSession{}",
      session.getDisplayName(), session.getID());
  *name_res.out = '\0';

  bool is_open = true;
  const ImGuiWindowFlags window_flags =
      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNavInputs;

  const bool is_modified = session.isModified();
  const bool is_active = (tab_manager_->getActiveTabIndex() == tab_index);
  int pushed_colors = 0;

  if (is_modified || is_active) {
    const ImVec4 tab_color = computeTabColor(is_modified, is_active);
    ImGui::PushStyleColor(ImGuiCol_Tab, tab_color);
    ImGui::PushStyleColor(ImGuiCol_TabSelected, tab_color);
    ImGui::PushStyleColor(ImGuiCol_TabHovered, tab_color);
    pushed_colors = 3;
  }

  if (ImGui::Begin(window_name_buf.data(), &is_open, window_flags)) {
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
        tab_manager_->getActiveTabIndex() != tab_index) {
      tab_manager_->setActiveTab(tab_index);
    }

    if (tab_manager_->getActiveTabIndex() == tab_index) {
      renderLightingToolbar();

      if (rendering_manager && map_renderer) {
        if (auto *state = rendering_manager->getRenderState(session.getID())) {
          map_panel_.render(session.getMap(), *state, map_renderer, anim_ticks);
        } else {
          spdlog::error("Error: RenderState not found for session {}",
                        static_cast<int>(session.getID()));
          ImGui::TextColored(SC::DANGER,
                             "Error: RenderState not found for session %d",
                             static_cast<int>(session.getID()));
        }
      }

      if (map_panel_.shouldShowContextMenu()) {
        context_menu_.show(map_panel_.getContextMenuPosition());
        map_panel_.clearContextMenuFlag();
      }

      out_context_action = context_menu_.render(UI::MapContextMenu::RenderContext{
          .document = &session,
          .history = &session,
          .clipboard = clipboard_,
          .brush_controller = brush_controller_,
          .pixel_perfect_active =
              selection_settings_ && selection_settings_->use_pixel_perfect,
          .allow_search = true,
      });
    } else {
      ImGui::TextDisabled("Click to activate this map");
    }
  }
  ImGui::End();

  if (pushed_colors > 0) {
    ImGui::PopStyleColor(pushed_colors);
  }

  if (!is_open) {
    if (on_close_requested_) {
      on_close_requested_(tab_index);
    } else {
      spdlog::error("MainWindow: close tab {} requested without deferred close "
                    "handler; ignoring mid-render close",
                    tab_index);
    }
    return false;
  }
  return true;
}

void MainWindow::renderIngamePreview(
    Domain::ChunkedMap *current_map, Rendering::MapRenderer *map_renderer,
    const Rendering::AnimationTicks *anim_ticks) {
  if (!view_settings_.show_ingame_box || !current_map) {
    return;
  }

  const glm::vec2 vp_size = map_panel_.getViewportSize();
  Domain::Position cursor_pos =
      (vp_size.x > 0.0f && vp_size.y > 0.0f)
          ? map_panel_.screenToTile(map_panel_.getViewportPos() +
                                    vp_size * 0.5f)
          : map_panel_.getCameraCenter();

  if (tab_manager_ && tab_manager_->getActiveSession()) {
    const auto &selection =
        tab_manager_->getActiveSession()->getSelectionService();
    if (const auto first_pos = selection.getFirstPosition()) {
      cursor_pos = *first_pos;
    }
  }

  ingame_box_window_.render(current_map, map_renderer, view_settings_,
                            cursor_pos, &view_settings_.show_ingame_box,
                            anim_ticks);
}

UI::MapContextAction
MainWindow::renderEditor(Domain::ChunkedMap *current_map,
                         Rendering::RenderingManager *rendering_manager,
                         const Rendering::AnimationTicks *anim_ticks) {
  auto *map_renderer =
      rendering_manager ? rendering_manager->getRenderer() : nullptr;
  auto *sprite_manager =
      map_renderer ? map_renderer->getSpriteManager() : nullptr;
  context_menu_.setSpriteManager(sprite_manager);

  if (ImGui::BeginMainMenuBar()) {
    menu_bar_.render();
    ImGui::EndMainMenuBar();
  }

  ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport());

  UI::MapContextAction context_action{};
  if (tab_manager_ && tab_manager_->getTabCount() > 0) {
    for (int i = 0; i < tab_manager_->getTabCount(); ++i) {
      auto *session = tab_manager_->getSession(i);
      if (!session) {
        continue;
      }
      if (!renderMapTab(i, *session, rendering_manager, map_renderer,
                        anim_ticks, context_action)) {
        break;
      }
    }
  } else {
    if (ImGui::Begin("Map")) {
      ImGui::TextDisabled("No maps open. Use File > New or File > Open.");
    }
    ImGui::End();
  }

  renderIngamePreview(current_map, map_renderer, anim_ticks);
  return context_action;
}

} // namespace MapEditor::Presentation
