#include "UI/Windows/BrowseTile/BrowseTileWindow.h"

#include "Core/ISessionUiState.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <imgui_internal.h>
#include <utility>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;
namespace Chrome = BrowseTile::FrameChrome;
using namespace Services::Properties;

constexpr float kWideEnterWidth = 540.0f;
constexpr float kWideExitWidth = 520.0f;
constexpr float kWideShortMinWidth = 480.0f;
constexpr float kWideShortMaxHeight = 340.0f;
constexpr float kMinSplitH = 0.32f;
constexpr float kMaxSplitH = 0.60f;
constexpr float kMinSplitV = 0.26f;
constexpr float kMaxSplitV = 0.70f;

[[nodiscard]] const Domain::ItemDefinitionStore *
resolveStore(const Services::ClientDataService *cd) noexcept {
  return cd ? &cd->getItemDefinitionStore() : nullptr;
}

} // namespace

BrowseTileWindow::BrowseTileWindow() = default;
BrowseTileWindow::~BrowseTileWindow() = default;

void BrowseTileWindow::resetInspectorState() noexcept {
  if (inspector_had_active_input_ && ImGui::GetCurrentContext() != nullptr) {
    ImGui::ClearActiveID();
  }
  inspector_had_active_input_ = false;
  current_pos_ = {-1, -1, -1};
  selected_target_ = {};
  pending_select_instance_id_ = 0u;
  last_selection_revision_ = 0u;
  inspector_.reset();
  stack_view_.reset(0u);
}

void BrowseTileWindow::reset() noexcept {
  resetInspectorState();
  last_session_id_ = 0u;
  last_map_key_ = 0u;
}

BrowseTileWindow::FrameAction
BrowseTileWindow::buildFlushAction() const noexcept {
  FrameAction act{};
  if (!selected_target_.isValid() ||
      !inspector_.hasUncommittedEdit(selected_target_)) {
    return act;
  }
  switch (selected_target_.kind) {
  case PropertyTargetKind::Item:
    act.inspector_action.commit_item = true;
    break;
  case PropertyTargetKind::Creature:
    act.inspector_action.commit_creature = true;
    break;
  case PropertyTargetKind::Spawn:
    act.inspector_action.commit_spawn = true;
    break;
  case PropertyTargetKind::None:
  default:
    break;
  }
  return act;
}

bool BrowseTileWindow::flushPendingEdit(
    const std::function<void(const FrameAction &)> &on_action) {
  const FrameAction act = buildFlushAction();
  if (inspector_had_active_input_) {
    if (ImGui::GetCurrentContext() != nullptr) {
      ImGui::ClearActiveID();
    }
    inspector_had_active_input_ = false;
  }
  if (!act.hasAction() || !on_action) {
    return false;
  }
  on_action(act);
  return true;
}

bool BrowseTileWindow::willSelectionSwitch(
    const RenderContext &ctx) const noexcept {
  if (!selected_target_.isValid() || !current_pos_.isValid()) {
    return false;
  }
  if (!ctx.selection || !ctx.map || ctx.selection->getUniqueTileCount() != 1u) {
    return true;
  }
  const auto first_pos = ctx.selection->getFirstPosition();
  if (!first_pos.has_value() || *first_pos != current_pos_) {
    return true;
  }
  if (ctx.selection->getRevision() != last_selection_revision_) {
    return true;
  }
  return pending_select_instance_id_ != 0u &&
         pending_select_instance_id_ != selected_target_.instance_id;
}

void BrowseTileWindow::flushPendingEditForCurrentTarget(
    const RenderContext &ctx,
    const std::function<void(FrameAction &&)> &emit_action) {
  if (!selected_target_.isValid()) {
    return;
  }
  const bool has_edit = inspector_.hasUncommittedEdit(selected_target_);
  if (inspector_had_active_input_) {
    if (ImGui::GetCurrentContext() != nullptr) {
      ImGui::ClearActiveID();
    }
    inspector_had_active_input_ = false;
  }
  if (!has_edit || !ctx.has_session || !ctx.map ||
      !PropertyPlanner::isTargetAlive(*ctx.map, selected_target_)) {
    return;
  }
  const uint64_t saved_sel_rev = last_selection_revision_;
  FrameAction flush_act = buildFlushAction();
  if (flush_act.hasAction()) {
    emit_action(std::move(flush_act));
    last_selection_revision_ = saved_sel_rev;
  }
}

void BrowseTileWindow::absorbSelectionRevision(
    const Services::Selection::SelectionService *selection) noexcept {
  if (selection) {
    last_selection_revision_ = selection->getRevision();
  }
}

void BrowseTileWindow::saveState(Core::ISessionUiState &ui_state) {
  auto &st = ui_state.getBrowseTileState();
  st.is_open = visible_;
  st.split_ratio_v = split_ratio_v_;
  st.split_ratio_h = split_ratio_h_;
}

void BrowseTileWindow::restoreState(const Core::ISessionUiState &ui_state) {
  const auto &st = ui_state.getBrowseTileState();
  visible_ = st.is_open;
  split_ratio_v_ = std::clamp(st.split_ratio_v, kMinSplitV, kMaxSplitV);
  split_ratio_h_ = std::clamp(st.split_ratio_h, kMinSplitH, kMaxSplitH);
}

BrowseTile::TileEntityInspector::Context
BrowseTileWindow::buildInspectorContext(const RenderContext &ctx,
                                        const Domain::Tile *tile) const noexcept {
  return BrowseTile::TileEntityInspector::Context{
      .map = ctx.map,
      .tile = tile,
      .tile_pos = current_pos_,
      .client_data = ctx.client_data,
      .sprite_manager = ctx.sprite_manager,
      .technical_items = ctx.technical_items,
      .brushes = ctx.brushes,
      .brush_controller = ctx.brush_controller,
      .app_settings = ctx.app_settings,
      .max_spawn_radius = ctx.max_spawn_radius,
      .map_mutation_epoch = ctx.map_mutation_epoch,
      .can_pick_teleport = ctx.can_pick_teleport,
      .can_add_container_item = ctx.can_add_container_item,
  };
}

BrowseTile::ChromeRenderContext
BrowseTileWindow::buildChromeContext(const RenderContext &ctx,
                                     const Domain::Tile *tile) const noexcept {
  return BrowseTile::ChromeRenderContext{
      .map = ctx.map,
      .tile = tile,
      .tile_pos = current_pos_,
      .client_data = ctx.client_data,
      .sprite_manager = ctx.sprite_manager,
      .technical_items = ctx.technical_items,
      .has_session = ctx.has_session,
  };
}

const Domain::Tile *
BrowseTileWindow::refreshFromSelection(const RenderContext &ctx) {
  if (!ctx.selection || !ctx.map || ctx.selection->getUniqueTileCount() != 1u) {
    if (selected_target_.isValid() || current_pos_.isValid()) {
      resetInspectorState();
    }
    return nullptr;
  }

  const auto first_pos = ctx.selection->getFirstPosition();
  if (!first_pos.has_value()) {
    resetInspectorState();
    return nullptr;
  }

  const bool pos_changed = (*first_pos != current_pos_);
  const uint64_t sel_rev = ctx.selection->getRevision();
  const bool selection_changed = (sel_rev != last_selection_revision_);
  last_selection_revision_ = sel_rev;

  current_pos_ = *first_pos;
  const Domain::Tile *tile = ctx.map->getTile(current_pos_);
  if (!tile) {
    resetInspectorState();
    return nullptr;
  }

  const bool pixel_perfect = ctx.selection_settings != nullptr &&
                             ctx.selection_settings->use_pixel_perfect;
  const TargetResolveOptions resolve_opts =
      TargetResolveOptions::fromViewSettings(ctx.view_settings, pixel_perfect,
                                             resolveStore(ctx.client_data));

  if (pos_changed || selection_changed) {
    selected_target_ = {};
  }

  if (pending_select_instance_id_ != 0u) {
    PropertyTarget resolved = PropertyTargetResolver::resolveByInstanceId(
        *ctx.map, current_pos_, pending_select_instance_id_);
    pending_select_instance_id_ = 0u;
    if (resolved.isValid()) {
      if (resolved.isNestedContainerItem()) {
        resolved.instance_id = resolved.container_path.front();
        resolved.container_path.clear();
      }
      selected_target_ = resolved;
    }
  }

  if (!selected_target_.isValid() || selected_target_.pos != current_pos_ ||
      !PropertyPlanner::isTargetAlive(*ctx.map, selected_target_)) {
    selected_target_ = PropertyTargetResolver::resolveForTileOpen(
        *ctx.map, ctx.selection, current_pos_, resolve_opts);
  }

  inspector_.sync(selected_target_, buildInspectorContext(ctx, tile),
                  pos_changed || selection_changed);
  return tile;
}

const Domain::Tile *
BrowseTileWindow::refetchLiveTileForInspector(const RenderContext &ctx) {
  if (!ctx.map || !current_pos_.isValid()) {
    resetInspectorState();
    return nullptr;
  }
  const Domain::Tile *live_tile = ctx.map->getTile(current_pos_);
  if (!live_tile) {
    resetInspectorState();
    return nullptr;
  }
  if (!selected_target_.isValid() || selected_target_.pos != current_pos_ ||
      !PropertyPlanner::isTargetAlive(*ctx.map, selected_target_)) {
    return refreshFromSelection(ctx);
  }
  inspector_.sync(selected_target_, buildInspectorContext(ctx, live_tile),
                  false);
  return live_tile;
}

void BrowseTileWindow::handleLocalStackSelection(
    const RenderContext &ctx, const Domain::Tile *tile,
    const Properties::TileStackAction &action,
    const std::function<void(FrameAction &&)> &emit_action) {
  if (!tile) return;
  PropertyTarget next{};
  if (action.kind == Properties::TileStackActionKind::SelectItem) {
    if (action.item_instance_id != 0u) {
      next = PropertyTarget{PropertyTargetKind::Item, current_pos_,
                            action.item_instance_id, {}};
    }
  } else if (action.kind == Properties::TileStackActionKind::SelectCreature) {
    const uint64_t id =
        action.item_instance_id != 0u
            ? action.item_instance_id
            : (tile->getCreature() ? tile->getCreature()->getInstanceId() : 0u);
    if (id != 0u) {
      next = PropertyTarget{PropertyTargetKind::Creature, current_pos_, id, {}};
    }
  } else if (action.kind == Properties::TileStackActionKind::SelectSpawn) {
    const uint64_t id =
        action.item_instance_id != 0u
            ? action.item_instance_id
            : (tile->getSpawn() ? tile->getSpawn()->getInstanceId() : 0u);
    if (id != 0u) {
      next = PropertyTarget{PropertyTargetKind::Spawn, current_pos_, id, {}};
    }
  }
  if (next.isValid()) {
    if (next != selected_target_) {
      flushPendingEditForCurrentTarget(ctx, emit_action);
    }
    selected_target_ = next;
    inspector_.sync(selected_target_, buildInspectorContext(ctx, tile), true);
  }
}

void BrowseTileWindow::updateLayoutMode(float avail_w,
                                        float avail_h) noexcept {
  const bool wide_short =
      (avail_w >= kWideShortMinWidth && avail_h < kWideShortMaxHeight);
  if (is_wide_layout_) {
    if (avail_w <= kWideExitWidth && !wide_short) is_wide_layout_ = false;
  } else if (avail_w >= kWideEnterWidth || wide_short) {
    is_wide_layout_ = true;
  }
}

void BrowseTileWindow::renderStackPane(
    const RenderContext &ctx, const Domain::Tile *tile, float width,
    float height, float hdr_h,
    const std::function<void(FrameAction &&)> &emit_action) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  const bool open = ImGui::BeginChild(
      "##BrowseTileStackPane", ImVec2(width, height), ImGuiChildFlags_None,
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar(1);

  if (open) {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float body_h = std::max(40.0f, height - hdr_h);
    const size_t item_count =
        tile ? ((tile->hasGround() ? 1u : 0u) + tile->getItemCount()) : 0u;
    const auto chrome_ctx = buildChromeContext(ctx, tile);
    const auto hdr_res = Chrome::renderStackHeader(
        chrome_ctx,
        {.item_count = item_count,
         .can_delete = chrome_ctx.has_session && selected_target_.isValid()},
        width, hdr_h);

    bool header_mutated = false;
    if (hdr_res.toggle_flag.has_value()) {
      emit_action(FrameAction{.toggle_flag = hdr_res.toggle_flag});
      header_mutated = true;
    }
    if (hdr_res.delete_requested && selected_target_.isValid()) {
      emit_action(FrameAction{.delete_target = selected_target_});
      header_mutated = true;
    }

    const Domain::Tile *live_tile =
        header_mutated
            ? ((ctx.map && current_pos_.isValid())
                   ? ctx.map->getTile(current_pos_)
                   : nullptr)
            : tile;
    if (live_tile) {
      ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + hdr_h));
      const Properties::TileStackRenderContext stack_ctx{
          .map = ctx.map,
          .tile = live_tile,
          .tile_pos = current_pos_,
          .client_data = ctx.client_data,
          .sprite_manager = ctx.sprite_manager,
          .brushes = ctx.brushes,
          .brush_controller = ctx.brush_controller,
          .technical_items = ctx.technical_items,
          .selected_target = selected_target_,
      };
      const Properties::TileStackViewOptions stack_opts{
          .show_toolbar = false,
          .selectable_entities = true,
          .always_show_entities_section = false,
          .enable_drag_reorder = true,
          .external_selection = true,
          .show_list_border = false,
          .list_child_id = "##BrowseTileStackList",
          .entities_child_id = "##BrowseTileEntities",
      };

      if (const auto act = stack_view_.render(stack_ctx, stack_opts, body_h);
          act.hasAction()) {
        using Properties::TileStackActionKind;
        if (act.kind == TileStackActionKind::SelectItem ||
            act.kind == TileStackActionKind::SelectCreature ||
            act.kind == TileStackActionKind::SelectSpawn) {
          handleLocalStackSelection(ctx, live_tile, act, emit_action);
        } else {
          emit_action(FrameAction{.stack_action = act});
        }
      }
    }
  }
  ImGui::EndChild();
}

void BrowseTileWindow::renderInspectorPane(
    const RenderContext &ctx, const Domain::Tile *tile, float width,
    float height, float hdr_h,
    const std::function<void(FrameAction &&)> &emit_action) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  const bool open = ImGui::BeginChild(
      "##BrowseTileInspectorPane", ImVec2(width, height), ImGuiChildFlags_None,
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar(1);

  if (open) {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float body_h = std::max(40.0f, height - hdr_h);
    const auto chrome_ctx = buildChromeContext(ctx, tile);

    if (Chrome::renderInspectorHeader(
            chrome_ctx, selected_target_,
            {.can_open_properties =
                 selected_target_.isValid() && ctx.can_open_properties,
             .cta_label = kInspectorCtaLabel.data()},
            width, hdr_h) &&
        selected_target_.isValid() && ctx.can_open_properties) {
      emit_action(FrameAction{.open_properties = selected_target_});
    }

    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + hdr_h));
    if (ImGui::BeginChild("##BrowseTilePropsScroll", ImVec2(width, body_h),
                          ImGuiChildFlags_AlwaysUseWindowPadding)) {
      if (auto insp_act =
              inspector_.render(selected_target_,
                                buildInspectorContext(ctx, tile));
          insp_act.hasAction()) {
        emit_action(FrameAction{.inspector_action = std::move(insp_act)});
      }
      inspector_had_active_input_ =
          ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          ImGui::IsAnyItemActive();
    }
    ImGui::EndChild();
  }
  ImGui::EndChild();
}

BrowseTileWindow::FrameAction
BrowseTileWindow::render(const RenderContext &ctx, bool *p_visible) {
  FrameAction returned_action{};
  if (p_visible) visible_ = *p_visible;
  bool *vis_ptr = p_visible ? p_visible : &visible_;
  if (p_visible && !*p_visible) return returned_action;

  if (focus_requested_) {
    ImGui::SetNextWindowFocus();
    focus_requested_ = false;
  }

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  const bool win_open = ImGui::Begin("Tile Properties###BrowseTile", vis_ptr,
                                     ImGuiWindowFlags_NoScrollbar |
                                         ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar(1);
  if (!win_open) {
    ImGui::End();
    return returned_action;
  }

  {
    Typography::ScopedFont body_f(Typography::Role::Body);
    if (ctx.registries_busy) {
      // Keep the dock node mounted without reading cleared registries or
      // wiping inspector selection if Stage 1 is cancelled.
      ImGui::End();
      return returned_action;
    }

    if (!ctx.read_only) {
      visible_ = *vis_ptr;
    }

    auto emitAction = [&](FrameAction &&act) {
      if (ctx.read_only || !act.hasAction()) return;
      if (ctx.on_action) {
        ctx.on_action(act);
      } else if (!returned_action.hasAction()) {
        returned_action = std::move(act);
      }
    };

    const uintptr_t map_key = reinterpret_cast<uintptr_t>(ctx.map);
    const bool same_map_session =
        ctx.map != nullptr && last_map_key_ == map_key &&
        ctx.session_id == last_session_id_;
    if (!ctx.read_only) {
      if (!ctx.map) {
        if (last_map_key_ != 0u || current_pos_.isValid() ||
            selected_target_.isValid() || pending_select_instance_id_ != 0u) {
          resetInspectorState();
        }
        last_map_key_ = 0u;
        last_session_id_ = 0u;
      } else if (last_map_key_ != 0u && !same_map_session) {
        resetInspectorState();
        last_map_key_ = map_key;
        last_session_id_ = ctx.session_id;
      } else {
        last_map_key_ = map_key;
        last_session_id_ = ctx.session_id;
        if (willSelectionSwitch(ctx)) {
          flushPendingEditForCurrentTarget(ctx, emitAction);
        }
      }
    }

    const Domain::Tile *tile = refreshFromSelection(ctx);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (!tile) {
      const char *empty_msg = "Select a single tile to inspect";
      const ImVec2 sz = ImGui::CalcTextSize(empty_msg);
      ImGui::SetCursorPosX(std::max(8.0f, (avail.x - sz.x) * 0.5f));
      ImGui::SetCursorPosY(std::max(8.0f, (avail.y - sz.y) * 0.5f));
      ImGui::TextColored(SC::MutedText(), "%s", empty_msg);
    } else {

      const float frame_h = ImGui::GetFrameHeight();
      const float hdr_h = std::max(30.0f, frame_h + 7.0f);
      const float avail_w = std::max(180.0f, avail.x);
      const float body_h = std::max(160.0f, avail.y);
      updateLayoutMode(avail_w, body_h);

      const ImVec2 body_origin = ImGui::GetCursorScreenPos();
      if (is_wide_layout_) {
        const float min_left = std::min(165.0f, avail_w * 0.40f);
        const float min_right = std::min(205.0f, avail_w * 0.45f);
        const float max_left =
            std::max(min_left, avail_w - Chrome::kSplitterW - min_right);
        const float left_w = std::clamp(std::floor(avail_w * split_ratio_h_),
                                        min_left, max_left);
        const float right_w =
            std::max(80.0f, avail_w - left_w - Chrome::kSplitterW);

        ImGui::SetCursorScreenPos(body_origin);
        renderStackPane(ctx, tile, left_w, body_h, hdr_h, emitAction);

        Chrome::renderVerticalSplitter(
            ImVec2(body_origin.x + left_w, body_origin.y), body_h, avail_w,
            kMinSplitH, kMaxSplitH, split_ratio_h_);

        if (const Domain::Tile *insp_tile = refetchLiveTileForInspector(ctx)) {
          ImGui::SetCursorScreenPos(
              ImVec2(body_origin.x + left_w + Chrome::kSplitterW,
                     body_origin.y));
          renderInspectorPane(ctx, insp_tile, right_w, body_h, hdr_h,
                              emitAction);
        }
      } else {
        const float min_top = std::min(120.0f, body_h * 0.40f);
        const float min_bot = std::min(140.0f, body_h * 0.45f);
        const float max_top =
            std::max(min_top, body_h - Chrome::kSplitterH - min_bot);
        const float top_h = std::clamp(std::floor(body_h * split_ratio_v_),
                                       min_top, max_top);
        const float bot_h =
            std::max(80.0f, body_h - top_h - Chrome::kSplitterH);

        ImGui::SetCursorScreenPos(body_origin);
        renderStackPane(ctx, tile, avail_w, top_h, hdr_h, emitAction);

        Chrome::renderHorizontalSplitter(
            ImVec2(body_origin.x, body_origin.y + top_h), avail_w, body_h,
            kMinSplitV, kMaxSplitV, split_ratio_v_);

        if (const Domain::Tile *insp_tile = refetchLiveTileForInspector(ctx)) {
          ImGui::SetCursorScreenPos(
              ImVec2(body_origin.x, body_origin.y + top_h + Chrome::kSplitterH));
          renderInspectorPane(ctx, insp_tile, avail_w, bot_h, hdr_h,
                              emitAction);
        }
      }

      if (!ctx.read_only &&
          ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          !ImGui::IsAnyItemActive() &&
          !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
          selected_target_.isValid() && current_pos_.isValid() && ctx.map &&
          ctx.map->getTile(current_pos_) != nullptr &&
          ImGui::IsKeyPressed(ImGuiKey_Delete)) {
        emitAction(FrameAction{.delete_target = selected_target_});
      }
    }
  }

  if (!ctx.read_only) {
    visible_ = *vis_ptr;
  }
  ImGui::End();
  return returned_action;
}

} // namespace MapEditor::UI
