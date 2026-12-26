#include "UI/Windows/BrowseTile/BrowseTileWindow.h"

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Core/ISessionUiState.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Properties/TileActionService.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <utility>
#include <variant>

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
  current_pos_ = {-1, -1, -1};
  current_tile_ = nullptr;
  selected_target_ = {};
  pending_select_instance_id_ = 0u;
  last_selection_revision_ = 0u;
  inspector_.reset();
  stack_view_.reset(0u);
}

void BrowseTileWindow::absorbSelectionRevision() noexcept {
  if (selection_) {
    last_selection_revision_ = selection_->getRevision();
  }
}

void BrowseTileWindow::setMap(Domain::ChunkedMap *map,
                              Services::ClientDataService *client_data,
                              Services::SpriteManager *sprite_manager) {
  const bool map_changed = (map_ != map);
  map_ = map;
  client_data_ = client_data;
  sprite_manager_ = sprite_manager;
  if (!map || map_changed) {
    resetInspectorState();
    if (!map) {
      selection_ = nullptr;
      document_ = nullptr;
      history_ = nullptr;
      uniqueness_index_ = nullptr;
    }
  }
}

void BrowseTileWindow::setSelection(
    const Services::Selection::SelectionService *selection) {
  if (selection_ == selection) {
    return;
  }
  selection_ = selection;
  last_selection_revision_ = 0u;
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

const char *BrowseTileWindow::resolveInspectorCtaLabel() const noexcept {
  if (!selected_target_.isValid()) {
    return "Properties";
  }
  if (selected_target_.kind == PropertyTargetKind::Spawn) {
    return "Creatures";
  }
  if (selected_target_.kind == PropertyTargetKind::Item) {
    const auto &caps = inspector_.getItemCapabilities();
    if (caps.is_teleport) return "Preview";
    if (caps.is_container) return "Open Stack";
    if (caps.is_podium) return "Customize";
    if (caps.shows_text_section) return "Full Editor";
  }
  return "Properties";
}

std::optional<size_t>
BrowseTileWindow::findSelectedItemStackIndex() const noexcept {
  if (!current_tile_ || selected_target_.kind != PropertyTargetKind::Item) {
    return std::nullopt;
  }
  const auto &items = current_tile_->getItems();
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i] && items[i]->getInstanceId() == selected_target_.instance_id) {
      return i;
    }
  }
  return std::nullopt;
}

BrowseTile::TileEntityInspector::Context
BrowseTileWindow::buildInspectorContext() const {
  return BrowseTile::TileEntityInspector::Context{
      .map = map_,
      .tile = current_tile_,
      .tile_pos = current_pos_,
      .document = document_,
      .history = history_,
      .client_data = client_data_,
      .sprite_manager = sprite_manager_,
      .technical_items = technical_items_,
      .brushes = brushes_,
      .app_settings = app_settings_,
      .uniqueness_index = uniqueness_index_,
      .max_spawn_radius = max_spawn_radius_,
      .on_open_properties = callbacks_.on_open_properties,
      .on_notify = callbacks_.on_notify,
  };
}

BrowseTile::ChromeRenderContext
BrowseTileWindow::buildChromeContext() const noexcept {
  return BrowseTile::ChromeRenderContext{
      .map = map_,
      .tile = current_tile_,
      .tile_pos = current_pos_,
      .client_data = client_data_,
      .sprite_manager = sprite_manager_,
      .technical_items = technical_items_,
      .has_session = (map_ != nullptr && document_ != nullptr &&
                      history_ != nullptr),
  };
}

void BrowseTileWindow::refreshFromSelection() {
  if (!selection_ || !map_ || selection_->getUniqueTileCount() != 1u) {
    if (current_tile_ != nullptr || selected_target_.isValid() ||
        current_pos_.isValid()) {
      resetInspectorState();
    }
    return;
  }

  const auto first_pos = selection_->getFirstPosition();
  if (!first_pos.has_value()) {
    resetInspectorState();
    return;
  }

  const bool pos_changed =
      (*first_pos != current_pos_) || (current_tile_ == nullptr);
  const uint64_t sel_rev = selection_->getRevision();
  const bool selection_changed = (sel_rev != last_selection_revision_);
  last_selection_revision_ = sel_rev;

  current_pos_ = *first_pos;
  current_tile_ = map_->getTile(current_pos_);
  if (!current_tile_) {
    resetInspectorState();
    return;
  }

  const bool pixel_perfect =
      selection_settings_ != nullptr && selection_settings_->use_pixel_perfect;
  const TargetResolveOptions resolve_opts =
      TargetResolveOptions::fromViewSettings(view_settings_, pixel_perfect,
                                             resolveStore(client_data_));

  if (pos_changed || selection_changed) {
    selected_target_ = {};
  }

  if (pending_select_instance_id_ != 0u) {
    PropertyTarget resolved = PropertyTargetResolver::resolveByInstanceId(
        *map_, current_pos_, pending_select_instance_id_);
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
      !PropertyPlanner::isTargetAlive(*map_, selected_target_)) {
    selected_target_ = PropertyTargetResolver::resolveForTileOpen(
        *map_, selection_, current_pos_, resolve_opts);
  }

  inspector_.sync(selected_target_, buildInspectorContext(),
                  pos_changed || selection_changed);
}

PropertyTarget BrowseTileWindow::computeSurvivingTargetAfterDelete(
    const PropertyTarget &deleted) const noexcept {
  if (!current_tile_ || !deleted.isValid()) return {};
  const auto &items = current_tile_->getItems();
  auto makeItem = [&](const Domain::Item *it) -> PropertyTarget {
    return it ? PropertyTarget{PropertyTargetKind::Item, current_pos_,
                               it->getInstanceId(), {}}
              : PropertyTarget{};
  };
  auto pickFallback = [&](bool skip_gnd, bool skip_cr,
                          bool skip_sp) -> PropertyTarget {
    for (size_t i = items.size(); i > 0u; --i) {
      if (items[i - 1u] &&
          (deleted.kind != PropertyTargetKind::Item ||
           items[i - 1u]->getInstanceId() != deleted.instance_id)) {
        return makeItem(items[i - 1u].get());
      }
    }
    if (!skip_gnd && current_tile_->getGround()) {
      return makeItem(current_tile_->getGround());
    }
    if (!skip_cr && current_tile_->getCreature()) {
      return {PropertyTargetKind::Creature, current_pos_,
              current_tile_->getCreature()->getInstanceId(), {}};
    }
    if (!skip_sp && current_tile_->getSpawn()) {
      return {PropertyTargetKind::Spawn, current_pos_,
              current_tile_->getSpawn()->getInstanceId(), {}};
    }
    return {};
  };

  if (deleted.kind == PropertyTargetKind::Item) {
    if (current_tile_->getGround() &&
        current_tile_->getGround()->getInstanceId() == deleted.instance_id) {
      return pickFallback(true, false, false);
    }
    for (size_t i = 0; i < items.size(); ++i) {
      if (items[i] && items[i]->getInstanceId() == deleted.instance_id) {
        if (i + 1u < items.size() && items[i + 1u]) {
          return makeItem(items[i + 1u].get());
        }
        if (i > 0u && items[i - 1u]) return makeItem(items[i - 1u].get());
        return pickFallback(false, false, false);
      }
    }
  } else if (deleted.kind == PropertyTargetKind::Creature) {
    return pickFallback(false, true, false);
  } else if (deleted.kind == PropertyTargetKind::Spawn) {
    return pickFallback(false, false, true);
  }
  return {};
}

void BrowseTileWindow::deleteTarget(const PropertyTarget &target) {
  if (!map_ || !document_ || !history_ || !target.isValid()) return;
  const PropertyTarget survivor =
      (target == selected_target_) ? computeSurvivingTargetAfterDelete(target)
                                   : selected_target_;
  const auto plan = TileActionService::planTileEntityDelete(*map_, target);
  const auto res =
      TileActionService::applyTileEntityDelete(*document_, *history_, plan);
  if (!res.applied) return;

  if (uniqueness_index_ && uniqueness_index_->isBuilt() &&
      !res.mutated_positions.empty()) {
    uniqueness_index_->onTilesMutated(*map_, res.mutated_positions);
  }
  absorbSelectionRevision();
  if (target == selected_target_) {
    selected_target_ = survivor;
  }
  current_tile_ = map_->getTile(current_pos_);
  if (!current_tile_ || !selection_ || selection_->getUniqueTileCount() != 1u) {
    refreshFromSelection();
  } else {
    inspector_.sync(selected_target_, buildInspectorContext(), true);
  }
}

void BrowseTileWindow::handleStackAction(
    const Properties::TileStackAction &action) {
  if (!action.hasAction() || !map_ || !current_tile_) return;

  const PropertyTarget item_target{PropertyTargetKind::Item, current_pos_,
                                   action.item_instance_id, {}};
  const auto makeCreatureTarget = [&](uint64_t id) -> PropertyTarget {
    const uint64_t cid =
        id != 0u ? id
                 : (current_tile_->getCreature()
                        ? current_tile_->getCreature()->getInstanceId()
                        : 0u);
    return cid != 0u ? PropertyTarget{PropertyTargetKind::Creature,
                                      current_pos_, cid, {}}
                     : PropertyTarget{};
  };
  const auto makeSpawnTarget = [&](uint64_t id) -> PropertyTarget {
    const uint64_t sid = id != 0u
                             ? id
                             : (current_tile_->getSpawn()
                                    ? current_tile_->getSpawn()->getInstanceId()
                                    : 0u);
    return sid != 0u ? PropertyTarget{PropertyTargetKind::Spawn, current_pos_,
                                      sid, {}}
                     : PropertyTarget{};
  };
  const Domain::ItemDefinitionStore *store = resolveStore(client_data_);
  auto applyStackMove = [&](uint64_t id, size_t dst_idx) {
    if (!document_ || !history_ || id == 0u) return;
    const auto plan = TileActionService::planTileStackMove(
        *map_, current_pos_, id, dst_idx, store, brushes_);
    if (TileActionService::applyTileStackMove(*document_, *history_, plan)
            .applied) {
      selected_target_ = {PropertyTargetKind::Item, current_pos_, id, {}};
      absorbSelectionRevision();
      inspector_.sync(selected_target_, buildInspectorContext(), true);
    }
  };

  switch (action.kind) {
  case Properties::TileStackActionKind::None:
    return;
  case Properties::TileStackActionKind::SelectItem:
    if (action.item_instance_id != 0u) {
      selected_target_ = item_target;
      inspector_.sync(selected_target_, buildInspectorContext(), true);
    }
    return;
  case Properties::TileStackActionKind::SelectCreature:
    if (const auto tgt = makeCreatureTarget(action.item_instance_id);
        tgt.isValid()) {
      selected_target_ = tgt;
      inspector_.sync(selected_target_, buildInspectorContext(), true);
    }
    return;
  case Properties::TileStackActionKind::SelectSpawn:
    if (const auto tgt = makeSpawnTarget(action.item_instance_id);
        tgt.isValid()) {
      selected_target_ = tgt;
      inspector_.sync(selected_target_, buildInspectorContext(), true);
    }
    return;
  case Properties::TileStackActionKind::OpenProperties: {
    const PropertyTarget tgt =
        action.item_instance_id != 0u ? item_target : selected_target_;
    if (tgt.isValid() && callbacks_.on_open_properties) {
      callbacks_.on_open_properties(tgt);
    }
    return;
  }
  case Properties::TileStackActionKind::OpenCreatureProperties:
    if (const auto tgt = makeCreatureTarget(action.item_instance_id);
        tgt.isValid() && callbacks_.on_open_properties) {
      selected_target_ = tgt;
      inspector_.sync(selected_target_, buildInspectorContext(), true);
      callbacks_.on_open_properties(tgt);
    }
    return;
  case Properties::TileStackActionKind::OpenSpawnProperties:
    if (const auto tgt = makeSpawnTarget(action.item_instance_id);
        tgt.isValid() && callbacks_.on_open_properties) {
      selected_target_ = tgt;
      inspector_.sync(selected_target_, buildInspectorContext(), true);
      callbacks_.on_open_properties(tgt);
    }
    return;
  case Properties::TileStackActionKind::MoveUp: {
    if (action.is_ground) return;
    const uint64_t id = action.item_instance_id != 0u
                            ? action.item_instance_id
                            : selected_target_.instance_id;
    const auto idx = action.item_instance_id != 0u
                         ? std::optional<size_t>(action.stack_index)
                         : findSelectedItemStackIndex();
    if (idx && *idx > 0u) applyStackMove(id, *idx - 1u);
    return;
  }
  case Properties::TileStackActionKind::MoveDown: {
    if (action.is_ground) return;
    const uint64_t id = action.item_instance_id != 0u
                            ? action.item_instance_id
                            : selected_target_.instance_id;
    const auto idx = action.item_instance_id != 0u
                         ? std::optional<size_t>(action.stack_index)
                         : findSelectedItemStackIndex();
    if (idx && *idx + 1u < current_tile_->getItemCount()) {
      applyStackMove(id, *idx + 1u);
    }
    return;
  }
  case Properties::TileStackActionKind::MoveItemToIndex:
    if (!action.is_ground) {
      applyStackMove(action.item_instance_id, action.target_stack_index);
    }
    return;
  case Properties::TileStackActionKind::Rotate: {
    const uint64_t id = action.item_instance_id != 0u
                            ? action.item_instance_id
                            : selected_target_.instance_id;
    if (id == 0u) return;
    bool rotated = false;
    if (callbacks_.on_rotate_item) {
      rotated = callbacks_.on_rotate_item(current_pos_, id);
    } else if (document_ && history_) {
      const auto plan = TileActionService::planItemRotate(
          *map_, {PropertyTargetKind::Item, current_pos_, id, {}}, store);
      rotated =
          TileActionService::applyItemRotate(*document_, *history_, plan).applied;
    }
    if (rotated) {
      absorbSelectionRevision();
      inspector_.sync(selected_target_, buildInspectorContext(), true);
    }
    return;
  }
  case Properties::TileStackActionKind::SwitchDoor: {
    const uint64_t id = action.item_instance_id != 0u
                            ? action.item_instance_id
                            : selected_target_.instance_id;
    if (id == 0u) return;
    bool switched = false;
    if (callbacks_.on_switch_door) {
      switched = callbacks_.on_switch_door(current_pos_, id);
    } else if (document_ && history_) {
      const auto plan = TileActionService::planDoorSwitch(
          *map_, {PropertyTargetKind::Item, current_pos_, id, {}}, brushes_,
          client_data_);
      switched =
          TileActionService::applyDoorSwitch(*document_, *history_, plan).applied;
    }
    if (switched) {
      absorbSelectionRevision();
      inspector_.sync(selected_target_, buildInspectorContext(), true);
    }
    return;
  }
  case Properties::TileStackActionKind::SelectRaw:
    if (action.server_id > 0u && callbacks_.on_select_raw) {
      callbacks_.on_select_raw(action.server_id);
    }
    return;
  case Properties::TileStackActionKind::Delete:
    deleteTarget(action.item_instance_id != 0u ? item_target : selected_target_);
    return;
  case Properties::TileStackActionKind::DeleteCreature:
    deleteTarget(makeCreatureTarget(action.item_instance_id));
    return;
  case Properties::TileStackActionKind::DeleteSpawn:
    deleteTarget(makeSpawnTarget(action.item_instance_id));
    return;
  case Properties::TileStackActionKind::MapContext:
    if (!std::holds_alternative<std::monostate>(action.context_action) &&
        callbacks_.on_context_action) {
      (void)callbacks_.on_context_action(action.context_action);
    }
    return;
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

void BrowseTileWindow::renderStackPane(float width, float height, float hdr_h,
                                       float ftr_h) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  const bool open = ImGui::BeginChild(
      "##BrowseTileStackPane", ImVec2(width, height), ImGuiChildFlags_None,
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar(1);

  if (open) {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float mid_h = std::max(40.0f, height - hdr_h - ftr_h);
    const size_t item_count =
        current_tile_ ? ((current_tile_->hasGround() ? 1u : 0u) +
                         current_tile_->getItemCount())
                      : 0u;
    Chrome::renderStackHeader(item_count, width, hdr_h);

    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + hdr_h));
    const Properties::TileStackRenderContext stack_ctx{
        .map = map_,
        .tile = current_tile_,
        .tile_pos = current_pos_,
        .client_data = client_data_,
        .sprite_manager = sprite_manager_,
        .brushes = brushes_,
        .brush_controller = brush_controller_,
        .technical_items = technical_items_,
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

    if (const auto act = stack_view_.render(stack_ctx, stack_opts, mid_h);
        act.hasAction()) {
      handleStackAction(act);
    }

    const bool has_session =
        (document_ != nullptr && history_ != nullptr && map_ != nullptr);
    const auto stack_idx = findSelectedItemStackIndex();
    const size_t stack_count =
        current_tile_ ? current_tile_->getItemCount() : 0u;
    const bool is_item = (selected_target_.kind == PropertyTargetKind::Item);
    const bool is_ground =
        is_item && current_tile_ && current_tile_->getGround() &&
        current_tile_->getGround()->getInstanceId() ==
            selected_target_.instance_id;

    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + hdr_h + mid_h));
    const auto ftr_act = Chrome::renderStackFooter(
        {.can_move_up = has_session && stack_idx.has_value() && (*stack_idx > 0u),
         .can_move_down = has_session && stack_idx.has_value() &&
                          (*stack_idx + 1u < stack_count),
         .can_delete = has_session && selected_target_.isValid(),
         .is_item = is_item,
         .is_ground = is_ground},
        width, ftr_h);
    if (ftr_act == BrowseTile::StackFooterAction::MoveUp) {
      handleStackAction({.kind = Properties::TileStackActionKind::MoveUp});
    } else if (ftr_act == BrowseTile::StackFooterAction::MoveDown) {
      handleStackAction({.kind = Properties::TileStackActionKind::MoveDown});
    } else if (ftr_act == BrowseTile::StackFooterAction::Delete) {
      deleteTarget(selected_target_);
    }
  }
  ImGui::EndChild();
}

void BrowseTileWindow::renderInspectorPane(float width, float height,
                                           float hdr_h, float ftr_h) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  const bool open = ImGui::BeginChild(
      "##BrowseTileInspectorPane", ImVec2(width, height), ImGuiChildFlags_None,
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar(1);

  if (open) {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float mid_h = std::max(40.0f, height - hdr_h - ftr_h);
    const auto chrome_ctx = buildChromeContext();

    Chrome::renderInspectorHeader(chrome_ctx, selected_target_, width, hdr_h);

    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + hdr_h));
    if (ImGui::BeginChild("##BrowseTilePropsScroll", ImVec2(width, mid_h),
                          ImGuiChildFlags_AlwaysUseWindowPadding)) {
      if (inspector_.render(selected_target_, buildInspectorContext())) {
        absorbSelectionRevision();
      }
    }
    ImGui::EndChild();

    const bool is_tp = selected_target_.kind == PropertyTargetKind::Item &&
                       inspector_.getItemCapabilities().is_teleport;
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + hdr_h + mid_h));
    const auto ftr_act = Chrome::renderInspectorFooter(
        chrome_ctx,
        {.is_teleport = is_tp,
         .can_pick_teleport =
             static_cast<bool>(callbacks_.on_pick_teleport_on_map),
         .can_open_properties = selected_target_.isValid() &&
                                static_cast<bool>(callbacks_.on_open_properties),
         .cta_label = resolveInspectorCtaLabel(),
         .teleport_dest =
             is_tp ? inspector_.getItemEdit().teleport_dest : std::nullopt},
        width, ftr_h);

    if (ftr_act == BrowseTile::InspectorFooterAction::PickTeleport &&
        callbacks_.on_pick_teleport_on_map) {
      callbacks_.on_pick_teleport_on_map(selected_target_);
    } else if (ftr_act == BrowseTile::InspectorFooterAction::GoToTeleport &&
               inspector_.getItemEdit().teleport_dest.has_value() &&
               callbacks_.on_jump_to_pos) {
      callbacks_.on_jump_to_pos(*inspector_.getItemEdit().teleport_dest);
    } else if (ftr_act == BrowseTile::InspectorFooterAction::OpenProperties &&
               selected_target_.isValid() && callbacks_.on_open_properties) {
      callbacks_.on_open_properties(selected_target_);
    }
  }
  ImGui::EndChild();
}

void BrowseTileWindow::render(bool *p_visible) {
  if (p_visible) visible_ = *p_visible;
  bool *vis_ptr = p_visible ? p_visible : &visible_;
  if (p_visible && !*p_visible) return;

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
    return;
  }

  {
    Typography::ScopedFont body_f(Typography::Role::Body);
    visible_ = *vis_ptr;
    refreshFromSelection();

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (!current_tile_) {
      const char *empty_msg = "Select a single tile to inspect";
      const ImVec2 sz = ImGui::CalcTextSize(empty_msg);
      ImGui::SetCursorPosX(std::max(8.0f, (avail.x - sz.x) * 0.5f));
      ImGui::SetCursorPosY(std::max(8.0f, (avail.y - sz.y) * 0.5f));
      ImGui::TextColored(SC::MutedText(), "%s", empty_msg);
    } else {
      const float frame_h = ImGui::GetFrameHeight();
      const float line_h = ImGui::GetTextLineHeight();
      const float top_bar_h = std::max(30.0f, frame_h + 7.0f);
      const float hdr_h = std::max(28.0f, line_h + 12.0f);
      const float ftr_h = std::max(32.0f, frame_h + 9.0f);

      const float avail_w = std::max(180.0f, avail.x);
      const float avail_h = std::max(200.0f, avail.y);
      updateLayoutMode(avail_w, avail_h);

      const ImVec2 win_origin = ImGui::GetCursorScreenPos();
      if (const auto toggle = Chrome::renderTopContextBar(
              buildChromeContext(), avail_w, top_bar_h);
          toggle.has_value() && map_ && document_ && history_) {
        const auto plan = TileActionService::planTileFlagToggle(
            *map_, current_pos_, toggle->flag, toggle->label);
        (void)TileActionService::applyTileFlagToggle(*document_, *history_,
                                                     plan);
      }

      const ImVec2 body_origin(win_origin.x, win_origin.y + top_bar_h);
      const float body_h = std::max(140.0f, avail_h - top_bar_h);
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
        renderStackPane(left_w, body_h, hdr_h, ftr_h);

        Chrome::renderVerticalSplitter(
            ImVec2(body_origin.x + left_w, body_origin.y), body_h, avail_w,
            kMinSplitH, kMaxSplitH, split_ratio_h_);

        ImGui::SetCursorScreenPos(
            ImVec2(body_origin.x + left_w + Chrome::kSplitterW, body_origin.y));
        renderInspectorPane(right_w, body_h, hdr_h, ftr_h);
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
        renderStackPane(avail_w, top_h, hdr_h, ftr_h);

        Chrome::renderHorizontalSplitter(
            ImVec2(body_origin.x, body_origin.y + top_h), avail_w, body_h,
            kMinSplitV, kMaxSplitV, split_ratio_v_);

        ImGui::SetCursorScreenPos(
            ImVec2(body_origin.x, body_origin.y + top_h + Chrome::kSplitterH));
        renderInspectorPane(avail_w, bot_h, hdr_h, ftr_h);
      }

      if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          !ImGui::IsAnyItemActive() &&
          !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
          selected_target_.isValid() && ImGui::IsKeyPressed(ImGuiKey_Delete)) {
        deleteTarget(selected_target_);
      }
    }
  }

  visible_ = *vis_ptr;
  ImGui::End();
}

} // namespace MapEditor::UI
