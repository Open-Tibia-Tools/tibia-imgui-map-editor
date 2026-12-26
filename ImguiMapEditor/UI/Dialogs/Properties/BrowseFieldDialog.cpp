#include "UI/Dialogs/Properties/BrowseFieldDialog.h"

#include "Core/Config.h"
#include "Domain/Tile.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include <algorithm>
#include <cfloat>
#include <format>
#include <imgui.h>
#include <string>
#include <utility>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;

[[nodiscard]] BrowseFieldAction
convertStackAction(Properties::TileStackAction &&src) {
  BrowseFieldAction out{
      .kind = BrowseFieldActionKind::None,
      .item_instance_id = src.item_instance_id,
      .stack_index = src.stack_index,
      .is_ground = src.is_ground,
      .server_id = src.server_id,
      .target_stack_index = src.target_stack_index,
      .context_action = std::move(src.context_action),
  };
  switch (src.kind) {
  case Properties::TileStackActionKind::None:
  case Properties::TileStackActionKind::SelectItem:
  case Properties::TileStackActionKind::SelectCreature:
  case Properties::TileStackActionKind::SelectSpawn:
    out.kind = BrowseFieldActionKind::None;
    break;
  case Properties::TileStackActionKind::OpenProperties:
    out.kind = BrowseFieldActionKind::OpenProperties;
    break;
  case Properties::TileStackActionKind::MoveUp:
    out.kind = BrowseFieldActionKind::MoveUp;
    break;
  case Properties::TileStackActionKind::MoveDown:
    out.kind = BrowseFieldActionKind::MoveDown;
    break;
  case Properties::TileStackActionKind::MoveItemToIndex:
    out.kind = BrowseFieldActionKind::MoveItemToIndex;
    break;
  case Properties::TileStackActionKind::SelectRaw:
    out.kind = BrowseFieldActionKind::SelectRaw;
    break;
  case Properties::TileStackActionKind::SwitchDoor:
    out.kind = BrowseFieldActionKind::SwitchDoor;
    break;
  case Properties::TileStackActionKind::Rotate:
    out.kind = BrowseFieldActionKind::Rotate;
    break;
  case Properties::TileStackActionKind::Delete:
    out.kind = BrowseFieldActionKind::Delete;
    break;
  case Properties::TileStackActionKind::OpenCreatureProperties:
    out.kind = BrowseFieldActionKind::OpenCreatureProperties;
    break;
  case Properties::TileStackActionKind::OpenSpawnProperties:
    out.kind = BrowseFieldActionKind::OpenSpawnProperties;
    break;
  case Properties::TileStackActionKind::DeleteCreature:
    out.kind = BrowseFieldActionKind::DeleteCreature;
    break;
  case Properties::TileStackActionKind::DeleteSpawn:
    out.kind = BrowseFieldActionKind::DeleteSpawn;
    break;
  case Properties::TileStackActionKind::MapContext:
    out.kind = BrowseFieldActionKind::MapContext;
    break;
  }
  return out;
}

} // namespace

BrowseFieldAction BrowseFieldDialog::render(const RenderContext &ctx) {
  BrowseFieldAction action{};
  if (!is_open_) {
    return action;
  }

  if (just_opened_) {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(450.0f, 560.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowFocus();
    just_opened_ = false;
  }
  ImGui::SetNextWindowSizeConstraints(ImVec2(340.0f, 320.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));

  bool open_flag = is_open_;
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking;

  if (ImGui::Begin("Browse Field###BrowseFieldDialog", &open_flag, flags)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    const ImGuiStyle &style = ImGui::GetStyle();
    const size_t total_items =
        ctx.tile ? ((ctx.tile->hasGround() ? 1u : 0u) + ctx.tile->getItemCount())
                 : 0u;

    {
      Typography::ScopedFont bold_f(Typography::Role::Body,
                                    Typography::Weight::Bold);
      const std::string hdr = std::format("Tile ({}, {}, {})", ctx.tile_pos.x,
                                          ctx.tile_pos.y, ctx.tile_pos.z);
      ImGui::TextColored(SC::HeaderText(), "%s", hdr.c_str());
    }
    ImGui::SameLine();
    {
      Typography::ScopedFont small_f(Typography::Role::Small);
      const std::string cnt =
          total_items == 0u
              ? std::string("Empty tile")
              : std::format("{} {}", total_items,
                            total_items == 1u ? "item" : "items");
      const float avail_x = ImGui::GetContentRegionAvail().x;
      const float txt_w = ImGui::CalcTextSize(cnt.c_str()).x;
      if (avail_x > txt_w) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail_x - txt_w);
      }
      ImGui::TextColored(SC::MutedText(), "%s", cnt.c_str());
    }

    ImGui::Spacing();

    const float footer_h =
        ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
    const float body_h =
        std::max(160.0f, ImGui::GetContentRegionAvail().y - footer_h);

    const bool popup_was_open =
        ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);

    const Properties::TileStackRenderContext stack_ctx{
        .map = ctx.map,
        .tile = ctx.tile,
        .tile_pos = ctx.tile_pos,
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .brushes = ctx.brushes,
        .brush_controller = ctx.brush_controller,
        .technical_items = ctx.technical_items,
    };
    const Properties::TileStackViewOptions stack_opts{
        .show_toolbar = true,
        .selectable_entities = false,
        .always_show_entities_section = true,
        .enable_drag_reorder = true,
        .external_selection = false,
        .show_list_border = true,
        .list_child_id = "##BrowseFieldList",
        .entities_child_id = "##BrowseFieldEntities",
    };

    action = convertStackAction(stack_view_.render(stack_ctx, stack_opts, body_h));

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    renderFooter(action);

    const bool any_popup_now =
        ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    if (!action.hasAction() &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::IsAnyItemActive() && !popup_was_open && !any_popup_now) {
      if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !had_popup_open_last_frame_) {
        action.kind = BrowseFieldActionKind::Close;
      } else {
        action = convertStackAction(stack_view_.checkItemKeyboardShortcuts());
      }
    }
    had_popup_open_last_frame_ = any_popup_now;
  }
  ImGui::End();

  if (!open_flag && !action.hasAction()) {
    action.kind = BrowseFieldActionKind::Close;
  }
  if (action.kind == BrowseFieldActionKind::Close) {
    close();
  }
  return action;
}

void BrowseFieldDialog::renderFooter(BrowseFieldAction &action) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const char *close_label = "Close";
  const float button_width = std::max(
      Config::UI::MODAL_BUTTON_W,
      ImGui::CalcTextSize(close_label).x + style.FramePadding.x * 2.0f + 16.0f);
  const float start_x =
      std::max(0.0f, ImGui::GetContentRegionAvail().x - button_width);
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);
  if (ImGui::Button(close_label, ImVec2(button_width, 0.0f))) {
    action.kind = BrowseFieldActionKind::Close;
  }
  Utils::SetTooltipOnHover("Close Browse Field (Esc)");
}

} // namespace MapEditor::UI
