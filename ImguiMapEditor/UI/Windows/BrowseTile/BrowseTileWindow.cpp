#include "UI/Windows/BrowseTile/BrowseTileWindow.h"

#include "Brushes/Helpers/DoorResolveUtils.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Core/ISessionUiState.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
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
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Windows/BrowseTile/ItemsListRenderer.h"
#include "UI/Windows/BrowseTile/SpawnCreatureRenderer.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <string>
#include <utility>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;
using namespace Services::Properties;

[[nodiscard]] const Domain::ItemDefinitionStore *
resolveStore(const Services::ClientDataService *cd) noexcept {
  return cd ? &cd->getItemDefinitionStore() : nullptr;
}

[[nodiscard]] std::optional<bool>
queryDoorOpenState(const Domain::Tile *tile, const Domain::Item *item,
                   const Brushes::BrushRegistry *brushes) noexcept {
  if (!tile || !item || !brushes) return std::nullopt;
  const uint32_t sid = item->getServerId();
  if (sid == 0u || sid > 0xFFFFu) return std::nullopt;
  const auto resolved = Brushes::resolveDoorTarget(tile, brushes, item);
  if (!resolved.wallBrush || resolved.item != item) return std::nullopt;
  if (const auto door =
          resolved.wallBrush->findDoorForItem(static_cast<uint16_t>(sid))) {
    return door->isOpen;
  }
  return std::nullopt;
}

} // namespace

BrowseTileWindow::BrowseTileWindow() = default;
BrowseTileWindow::~BrowseTileWindow() = default;

void BrowseTileWindow::resetInspectorState() noexcept {
  current_pos_ = {-1, -1, -1};
  current_tile_ = nullptr;
  selected_target_ = {};
  pending_select_instance_id_ = 0u;
  inspector_.reset();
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
    if (!map) selection_ = nullptr;
  }
  ensureRenderersInitialized();
}

void BrowseTileWindow::setSession(Core::IMapDocumentView *document,
                                  Core::ISessionHistoryView *history) {
  document_ = document;
  history_ = history;
}

void BrowseTileWindow::setSelection(
    const Services::Selection::SelectionService *selection) {
  selection_ = selection;
}

void BrowseTileWindow::setTechnicalItemRegistry(
    const Services::TechnicalItemRegistry *tech_items) {
  technical_items_ = tech_items;
}

void BrowseTileWindow::setBrushRegistry(const Brushes::BrushRegistry *brushes) {
  brushes_ = brushes;
}

void BrowseTileWindow::setAppSettings(
    const Services::AppSettings *app_settings) {
  app_settings_ = app_settings;
}

void BrowseTileWindow::setViewSettings(
    const Services::ViewSettings *view_settings) {
  view_settings_ = view_settings;
}

void BrowseTileWindow::setUniquenessIndex(
    PropertyUniquenessIndex *uniqueness_index) {
  uniqueness_index_ = uniqueness_index;
}

void BrowseTileWindow::setTeleportPreviewProvider(
    const Core::TeleportPreviewProvider *provider) {
  teleport_preview_provider_ = provider;
}

void BrowseTileWindow::setCallbacks(Callbacks callbacks) {
  callbacks_ = std::move(callbacks);
}

void BrowseTileWindow::saveState(Core::ISessionUiState &ui_state) {
  ui_state.getBrowseTileState().is_open = visible_;
}

void BrowseTileWindow::restoreState(const Core::ISessionUiState &ui_state) {
  visible_ = ui_state.getBrowseTileState().is_open;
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
      .teleport_preview_provider = teleport_preview_provider_,
      .max_spawn_radius = max_spawn_radius_,
      .on_open_properties = callbacks_.on_open_properties,
      .on_open_container_add = callbacks_.on_open_container_add,
      .on_remove_container_item = callbacks_.on_remove_container_item,
      .on_jump_to_pos = callbacks_.on_jump_to_pos,
      .on_pick_teleport_on_map = callbacks_.on_pick_teleport_on_map,
      .on_notify = callbacks_.on_notify,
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
  current_pos_ = *first_pos;
  current_tile_ = map_->getTile(current_pos_);
  if (!current_tile_) {
    resetInspectorState();
    return;
  }

  const TargetResolveOptions resolve_opts = TargetResolveOptions::fromViewSettings(
      view_settings_, false, resolveStore(client_data_));

  if (pos_changed) {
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

  inspector_.sync(selected_target_, buildInspectorContext(), pos_changed);
}

void BrowseTileWindow::deleteTarget(const PropertyTarget &target) {
  if (!map_ || !document_ || !history_ || !target.isValid()) {
    return;
  }
  const auto plan = TileActionService::planTileEntityDelete(*map_, target);
  const auto res =
      TileActionService::applyTileEntityDelete(*document_, *history_, plan);
  if (res.applied) {
    if (uniqueness_index_ && uniqueness_index_->isBuilt() &&
        !res.mutated_positions.empty()) {
      uniqueness_index_->onTilesMutated(*map_, res.mutated_positions);
    }
    if (target == selected_target_) {
      selected_target_ = {};
    }
    refreshFromSelection();
  }
}

void BrowseTileWindow::handleItemListAction(
    const BrowseTile::ItemListAction &action) {
  if (!action.hasAction() || !map_ || !current_tile_) {
    return;
  }

  const PropertyTarget row_target{
      .kind = PropertyTargetKind::Item,
      .pos = current_pos_,
      .instance_id = action.instance_id,
  };

  switch (action.kind) {
  case BrowseTile::ItemListActionKind::None:
    return;

  case BrowseTile::ItemListActionKind::SelectItem:
    if (action.instance_id != 0u) {
      selected_target_ = row_target;
      inspector_.sync(selected_target_, buildInspectorContext(), true);
    }
    return;

  case BrowseTile::ItemListActionKind::OpenProperties: {
    const PropertyTarget tgt =
        action.instance_id != 0u ? row_target : selected_target_;
    if (tgt.isValid() && callbacks_.on_open_properties) {
      callbacks_.on_open_properties(tgt);
    }
    return;
  }

  case BrowseTile::ItemListActionKind::MoveUp: {
    if (!document_ || !history_) return;
    const std::optional<size_t> idx =
        action.instance_id != 0u ? std::optional<size_t>(action.stack_index)
                                 : findSelectedItemStackIndex();
    if (!idx || *idx == 0u) return;
    const auto plan = TileActionService::planTileStackSwap(*map_, current_pos_,
                                                           *idx, *idx - 1u);
    (void)TileActionService::applyTileStackSwap(*document_, *history_, plan);
    return;
  }

  case BrowseTile::ItemListActionKind::MoveDown: {
    if (!document_ || !history_) return;
    const std::optional<size_t> idx =
        action.instance_id != 0u ? std::optional<size_t>(action.stack_index)
                                 : findSelectedItemStackIndex();
    if (!idx || *idx + 1u >= current_tile_->getItemCount()) return;
    const auto plan = TileActionService::planTileStackSwap(*map_, current_pos_,
                                                           *idx, *idx + 1u);
    (void)TileActionService::applyTileStackSwap(*document_, *history_, plan);
    return;
  }

  case BrowseTile::ItemListActionKind::SwapItems: {
    if (!document_ || !history_) return;
    const auto plan = TileActionService::planTileStackSwap(
        *map_, current_pos_, action.stack_index, action.target_stack_index);
    (void)TileActionService::applyTileStackSwap(*document_, *history_, plan);
    if (action.instance_id != 0u) {
      selected_target_ = row_target;
      inspector_.sync(selected_target_, buildInspectorContext(), true);
    }
    return;
  }

  case BrowseTile::ItemListActionKind::RotateItem: {
    const uint64_t id = action.instance_id != 0u ? action.instance_id
                                                 : selected_target_.instance_id;
    if (id == 0u) return;
    if (callbacks_.on_rotate_item) {
      (void)callbacks_.on_rotate_item(current_pos_, id);
    } else if (document_ && history_) {
      const PropertyTarget tgt{PropertyTargetKind::Item, current_pos_, id, {}};
      const auto plan = TileActionService::planItemRotate(
          *map_, tgt, resolveStore(client_data_));
      (void)TileActionService::applyItemRotate(*document_, *history_, plan);
    }
    return;
  }

  case BrowseTile::ItemListActionKind::SwitchDoor: {
    const uint64_t id = action.instance_id != 0u ? action.instance_id
                                                 : selected_target_.instance_id;
    if (id == 0u) return;
    if (callbacks_.on_switch_door) {
      (void)callbacks_.on_switch_door(current_pos_, id);
    } else if (document_ && history_) {
      const PropertyTarget tgt{PropertyTargetKind::Item, current_pos_, id, {}};
      const auto plan =
          TileActionService::planDoorSwitch(*map_, tgt, brushes_, client_data_);
      (void)TileActionService::applyDoorSwitch(*document_, *history_, plan);
    }
    return;
  }

  case BrowseTile::ItemListActionKind::SelectRaw: {
    uint16_t sid = action.server_id;
    if (sid == 0u && selected_target_.kind == PropertyTargetKind::Item) {
      if (const Domain::Item *sel = PropertyPlanner::findItemByInstanceId(
              *current_tile_, selected_target_.instance_id);
          sel && !sel->isInvalidOtbmItem() && sel->getServerId() <= 0xFFFFu) {
        sid = static_cast<uint16_t>(sel->getServerId());
      }
    }
    if (sid > 0u && callbacks_.on_select_raw) {
      callbacks_.on_select_raw(sid);
    }
    return;
  }

  case BrowseTile::ItemListActionKind::DeleteSelected:
    deleteTarget(selected_target_);
    return;

  case BrowseTile::ItemListActionKind::DeleteItem:
    deleteTarget(row_target);
    return;
  }
}

void BrowseTileWindow::handleSpawnCreatureAction(
    BrowseTile::SpawnCreatureActionKind action) {
  if (!current_tile_ || action == BrowseTile::SpawnCreatureActionKind::None) {
    return;
  }
  const auto makeSpawnTarget = [&]() -> PropertyTarget {
    return current_tile_->getSpawn()
               ? PropertyTarget{PropertyTargetKind::Spawn, current_pos_,
                                current_tile_->getSpawn()->getInstanceId(), {}}
               : PropertyTarget{};
  };
  const auto makeCreatureTarget = [&]() -> PropertyTarget {
    return current_tile_->getCreature()
               ? PropertyTarget{PropertyTargetKind::Creature, current_pos_,
                                current_tile_->getCreature()->getInstanceId(),
                                {}}
               : PropertyTarget{};
  };

  switch (action) {
  case BrowseTile::SpawnCreatureActionKind::None:
    return;
  case BrowseTile::SpawnCreatureActionKind::SelectSpawn:
    selected_target_ = makeSpawnTarget();
    inspector_.sync(selected_target_, buildInspectorContext(), true);
    return;
  case BrowseTile::SpawnCreatureActionKind::SelectCreature:
    selected_target_ = makeCreatureTarget();
    inspector_.sync(selected_target_, buildInspectorContext(), true);
    return;
  case BrowseTile::SpawnCreatureActionKind::OpenSpawnProperties:
    if (const auto tgt = makeSpawnTarget();
        tgt.isValid() && callbacks_.on_open_properties) {
      selected_target_ = tgt;
      callbacks_.on_open_properties(tgt);
    }
    return;
  case BrowseTile::SpawnCreatureActionKind::OpenCreatureProperties:
    if (const auto tgt = makeCreatureTarget();
        tgt.isValid() && callbacks_.on_open_properties) {
      selected_target_ = tgt;
      callbacks_.on_open_properties(tgt);
    }
    return;
  case BrowseTile::SpawnCreatureActionKind::DeleteSpawn:
    deleteTarget(makeSpawnTarget());
    return;
  case BrowseTile::SpawnCreatureActionKind::DeleteCreature:
    deleteTarget(makeCreatureTarget());
    return;
  }
}

void BrowseTileWindow::renderItemsColumn() {
  if (!current_tile_) {
    return;
  }
  const bool has_session =
      (document_ != nullptr && history_ != nullptr && map_ != nullptr);
  const Domain::Item *sel_item =
      (selected_target_.kind == PropertyTargetKind::Item)
          ? PropertyPlanner::findItemByInstanceId(*current_tile_,
                                                  selected_target_.instance_id)
          : nullptr;
  const std::optional<size_t> stack_idx = findSelectedItemStackIndex();
  const size_t stack_count = current_tile_->getItemCount();

  BrowseTile::ToolbarFlags tb{};
  tb.can_open_properties = selected_target_.isValid() &&
                           static_cast<bool>(callbacks_.on_open_properties);
  tb.can_move_up = has_session && stack_idx.has_value() && (*stack_idx > 0u);
  tb.can_move_down =
      has_session && stack_idx.has_value() && (*stack_idx + 1u < stack_count);
  tb.can_delete = has_session && selected_target_.isValid();
  tb.spawn_selected = (selected_target_.kind == PropertyTargetKind::Spawn);
  tb.creature_selected = (selected_target_.kind == PropertyTargetKind::Creature);

  if (sel_item) {
    const uint32_t sid = sel_item->getServerId();
    tb.can_select_raw = !sel_item->isInvalidOtbmItem() && sid > 0u &&
                        sid <= 0xFFFFu &&
                        static_cast<bool>(callbacks_.on_select_raw);
    tb.can_rotate = has_session &&
                    TileActionService::planItemRotate(*map_, selected_target_,
                                                      resolveStore(client_data_))
                        .has_changes;
    tb.can_switch_door = has_session &&
                         TileActionService::planDoorSwitch(
                             *map_, selected_target_, brushes_, client_data_)
                             .has_changes;
    if (tb.can_switch_door) {
      tb.door_is_open =
          queryDoorOpenState(current_tile_, sel_item, brushes_).value_or(false);
    }
  }

  if (const auto tb_kind = items_list_renderer_->renderToolbar(tb);
      tb_kind != BrowseTile::ItemListActionKind::None) {
    handleItemListAction({.kind = tb_kind});
  }
  if (!current_tile_) {
    return;
  }

  constexpr float kSpawnCreatureReserved = 136.0f;
  const float avail = ImGui::GetContentRegionAvail().y;
  const float list_height = std::max(64.0f, avail - kSpawnCreatureReserved);

  BrowseTile::ItemListAction list_action{};
  if (ImGui::BeginChild("ItemsList", ImVec2(0.0f, list_height),
                        ImGuiChildFlags_Borders)) {
    const BrowseTile::ItemsListContext list_ctx{
        .map = map_,
        .tile = current_tile_,
        .tile_pos = current_pos_,
        .selected_item_instance_id =
            (selected_target_.kind == PropertyTargetKind::Item)
                ? selected_target_.instance_id
                : 0u,
        .client_data = client_data_,
        .sprite_manager = sprite_manager_,
        .technical_items = technical_items_,
        .brushes = brushes_,
        .has_session = has_session,
        .can_open_properties = static_cast<bool>(callbacks_.on_open_properties),
        .can_select_raw = static_cast<bool>(callbacks_.on_select_raw),
    };
    list_action = items_list_renderer_->renderList(list_ctx);
  }
  ImGui::EndChild();

  if (list_action.hasAction()) {
    handleItemListAction(list_action);
  }
  if (!current_tile_) {
    return;
  }
  if (const auto drag_del =
          items_list_renderer_->checkDragOutDeletion(current_tile_);
      drag_del.hasAction()) {
    handleItemListAction(drag_del);
  }
  if (!current_tile_) {
    return;
  }

  const auto sc_action = spawn_creature_renderer_->render(
      current_tile_, selected_target_.kind,
      static_cast<bool>(callbacks_.on_open_properties), has_session);
  handleSpawnCreatureAction(sc_action);
}

void BrowseTileWindow::renderTileProperties() {
  if (!current_tile_) {
    return;
  }
  const Domain::TileFlag flags = current_tile_->getFlags();
  const bool has_ground = current_tile_->hasGround();
  const bool is_house_tile = current_tile_->isHouseTile();
  const bool has_session =
      (map_ != nullptr && document_ != nullptr && history_ != nullptr);
  const float sp = ImGui::GetStyle().ItemSpacing.x;

  auto draw_flag_toggle = [&](const char *id, const char *icon,
                              Domain::TileFlag flag, const char *label,
                              const ImVec4 &active_color, bool same_line) {
    if (same_line) ImGui::SameLine(0.0f, sp);
    const bool active = Domain::hasFlag(flags, flag);
    const bool house_pz_locked =
        active && flag == Domain::TileFlag::ProtectionZone && is_house_tile;
    const bool can_toggle =
        has_session && (active ? !house_pz_locked : has_ground);

    const char *hint = can_toggle        ? " (click to toggle)"
                       : house_pz_locked ? " (required by house tile)"
                                         : " (requires ground)";
    const std::string tip =
        std::format("{}: {}{}", label, active ? "Yes" : "No", hint);

    if (Utils::RenderSquareIconButton(id, icon, tip.c_str(), active,
                                      !can_toggle, active_color)) {
      const auto plan = TileActionService::planTileFlagToggle(
          *map_, current_pos_, flag, label);
      (void)TileActionService::applyTileFlagToggle(*document_, *history_, plan);
    }
  };

  ImGui::Spacing();
  draw_flag_toggle("pz", ICON_FA_SHIELD, Domain::TileFlag::ProtectionZone,
                   "Protection Zone", SC::SAVED, false);
  draw_flag_toggle("nopvp", ICON_FA_HAND, Domain::TileFlag::NoPvp, "No PvP",
                   SC::INFO, true);
  draw_flag_toggle("nologout", ICON_FA_DOOR_CLOSED, Domain::TileFlag::NoLogout,
                   "No Logout", SC::WARNING, true);
  draw_flag_toggle("pvp", ICON_FA_SKULL, Domain::TileFlag::PvpZone, "PvP Zone",
                   SC::DANGER, true);

  ImGui::SameLine(0.0f, sp * 2.0f);
  ImGui::AlignTextToFramePadding();
  if (is_house_tile) {
    ImGui::TextColored(SC::HeaderText(), "House: %u",
                       current_tile_->getHouseId());
  } else {
    ImGui::TextColored(SC::MutedText(), "House: none");
  }
}

void BrowseTileWindow::renderPropertiesColumn() {
  if (!current_tile_) {
    return;
  }
  renderTileProperties();
  ImGui::Spacing();
  ImGui::Separator();

  if (ImGui::BeginChild("##BrowseTilePropsScroll", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_None)) {
    inspector_.render(selected_target_, buildInspectorContext());
  }
  ImGui::EndChild();
}

void BrowseTileWindow::renderFooter() const {
  if (!current_tile_) {
    return;
  }
  size_t item_count = current_tile_->hasGround() ? 1u : 0u;
  item_count += current_tile_->getItemCount();
  Typography::ScopedFont small_f(Typography::Role::Small);
  const std::string text =
      current_tile_->isHouseTile()
          ? std::format("Count {} | Pos: {}, {}, {} | House: {}", item_count,
                        current_pos_.x, current_pos_.y, current_pos_.z,
                        current_tile_->getHouseId())
          : std::format("Count {} | Pos: {}, {}, {} | House: none", item_count,
                        current_pos_.x, current_pos_.y, current_pos_.z);
  ImGui::TextColored(SC::MutedText(), "%s", text.c_str());
}

void BrowseTileWindow::render(bool *p_visible) {
  if (p_visible) {
    visible_ = *p_visible;
  }

  bool *vis_ptr = p_visible ? p_visible : &visible_;
  if (p_visible && !*p_visible) {
    return;
  }

  if (focus_requested_) {
    ImGui::SetNextWindowFocus();
    focus_requested_ = false;
  }

  if (!ImGui::Begin("Tile Properties###BrowseTile", vis_ptr,
                    ImGuiWindowFlags_None)) {
    ImGui::End();
    return;
  }

  {
    Typography::ScopedFont body_f(Typography::Role::Body);
    visible_ = *vis_ptr;
    refreshFromSelection();

    if (!current_tile_) {
      const ImVec2 content_size = ImGui::GetContentRegionAvail();
      const char *empty_msg = "Select a single tile to inspect";
      const float text_width = ImGui::CalcTextSize(empty_msg).x;
      ImGui::SetCursorPosX(
          std::max(0.0f, (content_size.x - text_width) * 0.5f));
      ImGui::SetCursorPosY(std::max(0.0f, content_size.y * 0.5f));
      ImGui::TextColored(SC::MutedText(), "%s", empty_msg);
    } else {
      ensureRenderersInitialized();

      const float footer_height = ImGui::GetTextLineHeightWithSpacing() + 4.0f;
      const float available_height =
          std::max(120.0f, ImGui::GetContentRegionAvail().y - footer_height);

      if (ImGui::BeginChild("TableArea", ImVec2(0.0f, available_height),
                            ImGuiChildFlags_None)) {
        if (ImGui::BeginTable("BrowseTileTable", 2,
                              ImGuiTableFlags_Resizable |
                                  ImGuiTableFlags_BordersInnerV)) {
          ImGui::TableSetupColumn("Items", ImGuiTableColumnFlags_WidthStretch,
                                  0.48f);
          ImGui::TableSetupColumn("Properties",
                                  ImGuiTableColumnFlags_WidthStretch, 0.52f);
          ImGui::TableHeadersRow();

          ImGui::TableNextRow();
          ImGui::TableSetColumnIndex(0);
          renderItemsColumn();

          ImGui::TableSetColumnIndex(1);
          renderPropertiesColumn();

          ImGui::EndTable();
        }
      }
      ImGui::EndChild();

      if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          !ImGui::IsAnyItemActive() &&
          !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
          selected_target_.isValid() && ImGui::IsKeyPressed(ImGuiKey_Delete)) {
        deleteTarget(selected_target_);
      }

      renderFooter();
    }
  }

  visible_ = *vis_ptr;
  ImGui::End();
}

void BrowseTileWindow::ensureRenderersInitialized() {
  if (!items_list_renderer_) {
    items_list_renderer_ = std::make_unique<BrowseTile::ItemsListRenderer>();
  }
  if (!spawn_creature_renderer_) {
    spawn_creature_renderer_ =
        std::make_unique<BrowseTile::SpawnCreatureRenderer>(sprite_manager_,
                                                            client_data_);
  } else {
    spawn_creature_renderer_->setContext(sprite_manager_, client_data_);
  }
}

} // namespace MapEditor::UI
