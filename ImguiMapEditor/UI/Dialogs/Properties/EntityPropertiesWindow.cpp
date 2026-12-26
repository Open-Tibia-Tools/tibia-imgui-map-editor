#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"

#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/Properties/CreatureSpawnSections.h"
#include "UI/Widgets/Properties/ItemPropertySections.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <format>
#include <imgui.h>
#include <optional>
#include <string>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;
using Services::Properties::ContainerPath;
using Services::Properties::ItemPropertyCapabilities;
using Services::Properties::PropertyTargetKind;

[[nodiscard]] std::string_view
resolveWindowTitle(const EntityPropertiesWindow::RenderContext &ctx) noexcept {
  if (!ctx.window_title_override.empty()) {
    return ctx.window_title_override;
  }
  if (ctx.kind == PropertyTargetKind::Creature) {
    return "Creature Properties";
  }
  if (ctx.kind == PropertyTargetKind::Spawn) {
    return "Spawn Properties";
  }
  if (ctx.item_caps != nullptr) {
    return Services::Properties::PropertyCapabilityResolver::
        resolveModalDisplayTitle(*ctx.item_caps);
  }
  return "Item Properties";
}

[[nodiscard]] Properties::ItemInitialFocus
resolveInitialItemFocus(const ItemPropertyCapabilities &caps) noexcept {
  if (caps.shows_text_section) {
    return Properties::ItemInitialFocus::Text;
  }
  if (caps.is_teleport) {
    return Properties::ItemInitialFocus::TeleportX;
  }
  if (caps.door_id_editable) {
    return Properties::ItemInitialFocus::DoorId;
  }
  if (caps.is_stackable || caps.has_charges) {
    return Properties::ItemInitialFocus::CountOrCharges;
  }
  return Properties::ItemInitialFocus::ActionId;
}

[[nodiscard]] ImVec2
resolveInitialWindowSize(const EntityPropertiesWindow::RenderContext &ctx,
                         bool has_container_stack) noexcept {
  if (has_container_stack) {
    return ImVec2(860.0f, 560.0f);
  }
  if (ctx.kind == PropertyTargetKind::Creature) {
    return ImVec2(410.0f, 320.0f);
  }
  if (ctx.kind == PropertyTargetKind::Spawn) {
    return ImVec2(680.0f, 440.0f);
  }
  if (ctx.item_caps != nullptr) {
    if (ctx.item_caps->is_podium) {
      return ImVec2(820.0f, 600.0f);
    }
    if (ctx.item_caps->is_teleport) {
      return ImVec2(530.0f, 650.0f);
    }
    if (ctx.item_caps->shows_text_section) {
      return ImVec2(460.0f, 440.0f);
    }
  }
  return ImVec2(430.0f, 360.0f);
}

[[nodiscard]] bool isImmediateChildOf(const ContainerPath &parent,
                                      const ContainerPath &candidate) noexcept {
  return candidate.size() == parent.size() + 1u &&
         std::equal(parent.begin(), parent.end(), candidate.begin());
}

} // namespace

EntityPropertiesWindow::WindowAction
EntityPropertiesWindow::render(const RenderContext &ctx) {
  WindowAction action{};
  if (!is_open_) {
    return action;
  }

  const bool has_container_stack =
      ctx.kind == PropertyTargetKind::Item &&
      ctx.container_session != nullptr && ctx.container_session->isOpen();

  if (just_opened_) {
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(resolveInitialWindowSize(ctx, has_container_stack),
                             ImGuiCond_Always);
    just_opened_ = false;
  }
  if (focus_requested_) {
    ImGui::SetNextWindowFocus();
    focus_requested_ = false;
  }

  const bool is_podium_single =
      !has_container_stack && ctx.kind == PropertyTargetKind::Item &&
      ctx.item_caps != nullptr && ctx.item_caps->is_podium;
  const bool is_teleport_single =
      !has_container_stack && ctx.kind == PropertyTargetKind::Item &&
      ctx.item_caps != nullptr && ctx.item_caps->is_teleport;
  const bool is_spawn_split =
      ctx.kind == PropertyTargetKind::Spawn && ctx.spawn && ctx.spawn_edit;
  const ImVec2 min_size =
      has_container_stack
          ? ImVec2(640.0f, 380.0f)
          : (is_podium_single
                 ? ImVec2(720.0f, 480.0f)
                 : (is_spawn_split
                        ? ImVec2(560.0f, 340.0f)
                        : (is_teleport_single ? ImVec2(420.0f, 460.0f)
                                              : ImVec2(340.0f, 220.0f))));
  ImGui::SetNextWindowSizeConstraints(min_size, ImVec2(FLT_MAX, FLT_MAX));

  std::array<char, 128> title_buf{};
  const std::string_view base_title = resolveWindowTitle(ctx);
  *std::format_to_n(title_buf.data(), title_buf.size() - 1,
                    "{}###EntityPropertiesWindow", base_title)
       .out = '\0';

  bool open_flag = is_open_;
  bool multiline_text_active = false;
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking;

  if (ImGui::Begin(title_buf.data(), &open_flag, flags)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    const ImGuiStyle &style = ImGui::GetStyle();
    const float footer_h =
        ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
    const float body_h =
        std::max(120.0f, ImGui::GetContentRegionAvail().y - footer_h);

    if (has_container_stack) {
      renderContainerStackBody(ctx, body_h, action, multiline_text_active);
    } else if (is_spawn_split) {
      renderSpawnSplitBody(ctx, body_h, action);
    } else {
      renderSingleColumnBody(ctx, body_h, action, multiline_text_active);
    }

    initial_field_focus_pending_ = false;

    ImGui::Separator();
    ImGui::Spacing();
    renderFooter(action);

    // Keyboard shortcuts when window is focused and no modal/popup is active
    const bool any_popup_open =
        ctx.modal_popup_open ||
        ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    if (!action.commit_requested && !action.cancel_requested &&
        !any_popup_open &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
      const bool enter_pressed = ImGui::IsKeyPressed(ImGuiKey_Enter) ||
                                 ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
      if (!ctx.teleport_picking_active && !ctx.suppress_escape_close &&
          !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        action.cancel_requested = true;
      } else if (enter_pressed &&
                 (!multiline_text_active || ImGui::GetIO().KeyCtrl)) {
        action.commit_requested = true;
      }
    }
  }
  ImGui::End();

  if (!open_flag && !action.commit_requested) {
    action.cancel_requested = true;
  }

  return action;
}

void EntityPropertiesWindow::renderSingleColumnBody(
    const RenderContext &ctx, float body_h, WindowAction &action,
    bool &multiline_text_active) {
  if (!ImGui::BeginChild("##EntityPropsBody", ImVec2(0.0f, body_h),
                         ImGuiChildFlags_None)) {
    ImGui::EndChild();
    return;
  }

  if (ctx.kind == PropertyTargetKind::Item && ctx.item && ctx.item_edit &&
      ctx.item_caps) {
    const Properties::ItemSectionContext item_ctx{
        .map = ctx.map,
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .technical_items = ctx.technical_items,
        .app_settings = ctx.app_settings,
        .outfit_picker_widget = &outfit_picker_,
        .teleport_preview_state = &teleport_preview_state_,
        .teleport_preview_provider = ctx.teleport_preview_provider,
        .validation = ctx.validation,
        .show_header = true,
        .show_inline_container = false,
        .compact_layout = false,
        .use_large_container_icons = ctx.use_large_container_icons,
        .teleport_picking_active = ctx.teleport_picking_active,
        .container_has_clipboard = false,
        .initial_focus = (initial_field_focus_pending_ &&
                          !ctx.teleport_picking_active)
                             ? resolveInitialItemFocus(*ctx.item_caps)
                             : Properties::ItemInitialFocus::None,
        .header_subtitle = ctx.item_header_subtitle,
        .id_scope = "ModalItemProps",
    };
    const auto res = Properties::renderItemPropertySections(
        *ctx.item, *ctx.item_edit, *ctx.item_caps,
        Properties::PropertyCommitMode::Buffered, item_ctx);
    action.edited |= res.changed;
    action.go_to_teleport |= res.go_to_teleport;
    action.pick_teleport_on_map |= res.pick_teleport_on_map;
    multiline_text_active |= res.multiline_text_active;
  } else if (ctx.kind == PropertyTargetKind::Creature && ctx.creature &&
             ctx.creature_edit) {
    const Properties::CreatureSectionContext creature_ctx{
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .app_settings = ctx.app_settings,
        .validation = ctx.validation,
        .tile_pos = ctx.tile_pos,
        .show_header = true,
        .compact_layout = false,
        .focus_spawn_time = initial_field_focus_pending_,
        .id_scope = "ModalCreatureProps",
    };
    const auto res = Properties::renderCreaturePropertySection(
        *ctx.creature, *ctx.creature_edit,
        Properties::PropertyCommitMode::Buffered, creature_ctx);
    action.edited |= res.changed;
  } else {
    ImGui::TextColored(SC::MutedText(), "No entity selected.");
  }

  ImGui::EndChild();
}

void EntityPropertiesWindow::renderSpawnSplitBody(const RenderContext &ctx,
                                                  float body_h,
                                                  WindowAction &action) {
  const float avail_w = ImGui::GetContentRegionAvail().x;
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const float left_w = std::clamp(avail_w * 0.42f, 240.0f,
                                  std::max(240.0f, avail_w - 300.0f - spacing));

  if (ImGui::BeginChild("##EntityPropsSpawnLeft", ImVec2(left_w, body_h),
                        ImGuiChildFlags_Borders)) {
    const Properties::SpawnSectionContext spawn_ctx{
        .map = ctx.map,
        .validation = ctx.validation,
        .max_radius = ctx.max_spawn_radius,
        .show_npc_radius_override = std::nullopt,
        .show_header = true,
        .compact_layout = false,
        .focus_radius = initial_field_focus_pending_,
        .id_scope = "ModalSpawnProps",
    };
    const auto res = Properties::renderSpawnPropertySection(
        *ctx.spawn, *ctx.spawn_edit, Properties::PropertyCommitMode::Buffered,
        spawn_ctx);
    action.edited |= res.changed;
  }
  ImGui::EndChild();

  ImGui::SameLine();

  if (ImGui::BeginChild("##EntityPropsSpawnCreatures", ImVec2(0.0f, body_h),
                        ImGuiChildFlags_Borders)) {
    const Properties::SpawnCreaturesPanelContext list_ctx{
        .map = ctx.map,
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .brushes = ctx.brushes,
        .brush_controller = ctx.brush_controller,
        .app_settings = ctx.app_settings,
        .id_scope = "ModalSpawnCreatures",
    };
    const auto res = Properties::renderSpawnCreaturesPanel(
        *ctx.spawn_edit, batch_spawn_time_,
        Properties::PropertyCommitMode::Buffered, list_ctx);
    action.edited |= res.changed;
    if (res.jump_to_pos.has_value()) {
      action.jump_to_pos = res.jump_to_pos;
    }
    if (res.open_creature_properties.has_value()) {
      action.open_entity_properties = res.open_creature_properties;
    }
    if (!std::holds_alternative<std::monostate>(res.context_action)) {
      action.context_action = res.context_action;
    }
  }
  ImGui::EndChild();
}

void EntityPropertiesWindow::renderContainerStackBody(
    const RenderContext &ctx, float body_h, WindowAction &action,
    bool &multiline_text_active) {
  const float avail_w = ImGui::GetContentRegionAvail().x;
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const float left_w = std::clamp(avail_w * 0.50f, 300.0f,
                                  std::max(300.0f, avail_w - 280.0f - spacing));

  // Left column: properties of active item in ContainerEditSession
  if (ImGui::BeginChild("##EntityPropsLeft", ImVec2(left_w, body_h),
                        ImGuiChildFlags_Borders)) {
    if (ctx.item && ctx.item_edit && ctx.item_caps) {
      const Properties::ItemSectionContext item_ctx{
          .map = ctx.map,
          .client_data = ctx.client_data,
          .sprite_manager = ctx.sprite_manager,
          .technical_items = ctx.technical_items,
          .app_settings = ctx.app_settings,
          .outfit_picker_widget = &outfit_picker_,
          .teleport_preview_state = &teleport_preview_state_,
          .teleport_preview_provider = ctx.teleport_preview_provider,
          .validation = ctx.validation,
          .show_header = true,
          .show_inline_container = false,
          .compact_layout = false,
          .use_large_container_icons = ctx.use_large_container_icons,
          .teleport_picking_active = ctx.teleport_picking_active,
          .container_has_clipboard =
              ctx.container_session->hasClipboardContents(),
          .initial_focus = (initial_field_focus_pending_ &&
                            !ctx.teleport_picking_active)
                               ? resolveInitialItemFocus(*ctx.item_caps)
                               : Properties::ItemInitialFocus::None,
          .header_subtitle = ctx.item_header_subtitle,
          .id_scope = "ModalContainerActiveItem",
      };
      const auto res = Properties::renderItemPropertySections(
          *ctx.item, *ctx.item_edit, *ctx.item_caps,
          Properties::PropertyCommitMode::Buffered, item_ctx);
      action.edited |= res.changed;
      action.go_to_teleport |= res.go_to_teleport;
      action.pick_teleport_on_map |= res.pick_teleport_on_map;
      multiline_text_active |= res.multiline_text_active;
    } else {
      ImGui::TextColored(SC::MutedText(), "Select an item to edit properties.");
    }
  }
  ImGui::EndChild();

  ImGui::SameLine();

  // Right column: FE-5 Tibia Backpack-Stack (top-to-bottom open containers)
  if (ImGui::BeginChild("##EntityPropsContainers", ImVec2(0.0f, body_h),
                        ImGuiChildFlags_Borders)) {
    renderContainerStackColumn(ctx, action);
  }
  ImGui::EndChild();
}

void EntityPropertiesWindow::renderContainerStackColumn(
    const RenderContext &ctx, WindowAction &action) {
  const auto &session = *ctx.container_session;
  const auto &open_containers = session.getOpenContainers();
  const auto &active_path = session.getActiveItemPath();

  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::HeaderText(), ICON_FA_BOX_OPEN " Containers");
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const std::string count_txt =
        std::format("({} open)", open_containers.size());
    ImGui::SameLine();
    const float avail_x = ImGui::GetContentRegionAvail().x;
    const float txt_w = ImGui::CalcTextSize(count_txt.c_str()).x;
    if (avail_x > txt_w) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail_x - txt_w);
    }
    ImGui::TextColored(SC::MutedText(), "%s", count_txt.c_str());
  }
  ImGui::Separator();
  ImGui::Spacing();

  const Properties::ContainerGridContext grid_ctx{
      .client_data = ctx.client_data,
      .sprite_manager = ctx.sprite_manager,
      .technical_items = ctx.technical_items,
  };

  if (ImGui::BeginChild("##ContainerStackScroll", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_None)) {
    for (size_t panel_idx = 0; panel_idx < open_containers.size();
         ++panel_idx) {
      const ContainerPath &path = open_containers[panel_idx];
      const Domain::Item *cont = session.getItemAt(path);
      if (!cont) {
        continue;
      }

      const std::optional<size_t> parent_slot =
          path.empty() ? std::nullopt : std::optional<size_t>(path.back());
      const bool is_container_active = (active_path == path);
      const std::optional<size_t> active_slot =
          isImmediateChildOf(path, active_path)
              ? std::optional<size_t>(active_path.back())
              : std::nullopt;

      ImGui::PushID(static_cast<int>(panel_idx));
      const Properties::ContainerGridOptions grid_opts{
          .panel_index = static_cast<uint32_t>(panel_idx),
          .parent_slot_index = parent_slot,
          .show_header = true,
          .is_container_active = is_container_active,
          .active_slot_index = active_slot,
          .use_large_icons = ctx.use_large_container_icons,
          .dockable_mode = false,
          .has_clipboard_contents = session.hasClipboardContents(),
          .allow_copy_paste = true,
          .allow_drag_drop = true,
          .allow_add_remove = true,
          .capacity_override = 0u,
          .id_scope = "TibiaStackPanel",
      };
      const auto grid_action =
          Properties::renderContainerGrid(*cont, grid_ctx, grid_opts);
      if (grid_action.hasAction() && !action.container_action.hasAction()) {
        action.container_action = grid_action;
      }
      ImGui::Spacing();
      ImGui::PopID();
    }
  }
  ImGui::EndChild();
}

void EntityPropertiesWindow::renderFooter(WindowAction &action) {
  // Pattern A right-aligned equal-width cluster: [OK] [Cancel]
  const ImGuiStyle &style = ImGui::GetStyle();
  const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
  const char *ok_label = ICON_FA_CHECK " OK";
  const char *cancel_label = "Cancel";
  const float button_width = std::max(
      Config::UI::MODAL_BUTTON_W,
      std::max(ImGui::CalcTextSize(ok_label).x,
               ImGui::CalcTextSize(cancel_label).x) +
          pad_x);
  const float spacing = style.ItemSpacing.x;
  const float total_width = button_width * 2.0f + spacing;
  const float start_x =
      std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width);

  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

  ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  if (ImGui::Button(ok_label, ImVec2(button_width, 0.0f))) {
    action.commit_requested = true;
  }
  ImGui::PopStyleColor(4);
  Utils::SetTooltipOnHover("Save property changes (Enter)");

  ImGui::SameLine(0.0f, spacing);

  ImVec4 cancel_bg = ImGui::GetStyleColorVec4(ImGuiCol_Button);
  cancel_bg.w *= 0.45f;
  ImGui::PushStyleColor(ImGuiCol_Button, cancel_bg);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  if (ImGui::Button(cancel_label, ImVec2(button_width, 0.0f))) {
    action.cancel_requested = true;
  }
  ImGui::PopStyleVar(1);
  ImGui::PopStyleColor(1);
  Utils::SetTooltipOnHover("Discard changes (Esc)");
}

} // namespace MapEditor::UI
