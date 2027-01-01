#include "UI/Dialogs/Properties/BrowseFieldDialog.h"

#include "Core/Config.h"
#include "Domain/Tile.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/StackFormat.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <imgui.h>
#include <string_view>
#include <utility>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;

[[nodiscard]] BrowseFieldAction
toBrowseFieldAction(Properties::TileStackAction &&src) {
  switch (src.kind) {
  case Properties::TileStackActionKind::None:
  case Properties::TileStackActionKind::SelectItem:
  case Properties::TileStackActionKind::SelectCreature:
  case Properties::TileStackActionKind::SelectSpawn:
    return std::monostate{};
  default:
    return std::move(src);
  }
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
      std::array<char, 64> hdr_buf{};
      const std::string_view hdr = MapEditor::Utils::formatToStack(
          hdr_buf, "Tile ({}, {}, {})", ctx.tile_pos.x, ctx.tile_pos.y,
          ctx.tile_pos.z);
      ImGui::PushStyleColor(ImGuiCol_Text, SC::HeaderText());
      ImGui::TextUnformatted(hdr.data(), hdr.data() + hdr.size());
      ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    {
      Typography::ScopedFont small_f(Typography::Role::Small);
      std::array<char, 32> cnt_buf{};
      const std::string_view cnt =
          total_items == 0u
              ? std::string_view("Empty tile")
              : MapEditor::Utils::formatToStack(
                    cnt_buf, "{} {}", total_items,
                    total_items == 1u ? "item" : "items");
      const float avail_x = ImGui::GetContentRegionAvail().x;
      const float txt_w =
          ImGui::CalcTextSize(cnt.data(), cnt.data() + cnt.size()).x;
      if (avail_x > txt_w) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail_x - txt_w);
      }
      ImGui::PushStyleColor(ImGuiCol_Text, SC::MutedText());
      ImGui::TextUnformatted(cnt.data(), cnt.data() + cnt.size());
      ImGui::PopStyleColor();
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

    action = toBrowseFieldAction(stack_view_.render(stack_ctx, stack_opts, body_h));

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    renderFooter(action);

    const bool any_popup_now =
        ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    if (!ctx.read_only && !hasBrowseFieldAction(action) &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::IsAnyItemActive() && !popup_was_open && !any_popup_now) {
      if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !had_popup_open_last_frame_) {
        action = BrowseFieldCloseAction{};
      } else {
        action = toBrowseFieldAction(stack_view_.checkItemKeyboardShortcuts());
      }
    }
    had_popup_open_last_frame_ = any_popup_now;
  }
  ImGui::End();

  if (ctx.read_only) {
    return std::monostate{};
  }
  if (!open_flag && !hasBrowseFieldAction(action)) {
    action = BrowseFieldCloseAction{};
  }
  if (std::holds_alternative<BrowseFieldCloseAction>(action)) {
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
    action = BrowseFieldCloseAction{};
  }
  Utils::SetTooltipOnHover("Close Browse Field (Esc)");
}

} // namespace MapEditor::UI
