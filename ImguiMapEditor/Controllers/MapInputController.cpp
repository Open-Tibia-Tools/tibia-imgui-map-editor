#include "MapInputController.h"
#include "Application/EditorSession.h"
#include "Application/Selection/FloorScopeHelper.h"
#include "Application/Selection/MagicWandSelector.h"
#include "Application/Selection/PixelPerfectSelectionStrategy.h"
#include "Application/Selection/SelectionActions.h"
#include "Application/Selection/SmartSelectionStrategy.h"
#include "Application/MapOperationHandler.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Types/HouseExitBrush.h"
#include <format>
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapEditingService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <spdlog/spdlog.h>
#include <vector>

namespace MapEditor::AppLogic {

using namespace Domain::Selection;

namespace {

Domain::Item *resolveMutableItem(Domain::ChunkedMap *map,
                                 const SelectionEntry &entry) {
  if (!map || !entry.isValid()) return nullptr;
  Domain::Tile *tile = map->getTile(entry.getPosition());
  if (!tile) return nullptr;
  if (entry.getType() == EntityType::Ground) return tile->getGround();
  if (entry.getType() == EntityType::Item) return tile->getItem(entry.getStackIndex());
  return nullptr;
}

bool isBorderOrGroundEntry(const Domain::ChunkedMap *map,
                           const SelectionEntry &entry,
                           const Services::ClientDataService *client_data) {
  if (!map || !entry.isValid()) return false;
  if (entry.getType() == EntityType::Ground) return true;
  if (entry.getType() != EntityType::Item) return false;
  const Domain::Tile *tile = map->getTile(entry.getPosition());
  const Domain::Item *item = tile ? tile->getItem(entry.getStackIndex()) : nullptr;
  if (!item) return false;
  if (Services::Selection::SelectionService::isBorderLayerItem(item)) return true;
  if (!item->getType() && client_data) {
    if (const auto *t = client_data->getItemTypeByServerId(item->getServerId())) {
      return t->isBorder() || (t->isOnBottom() && t->alwaysOnTopOrder() == 1);
    }
  }
  return false;
}
void applySingleEntrySelection(Services::Selection::SelectionService &selection,
                               Domain::ChunkedMap *map,
                               const SelectionEntry &entry, bool toggle,
                               bool border_is_ground,
                               const Services::ClientDataService *client_data) {
  const bool group_border = border_is_ground && isBorderOrGroundEntry(map, entry, client_data);
  if (toggle) {
    if (group_border) selection.toggleGroundAndBorders(map, entry.getPosition());
    else selection.toggleEntity(map, entry);
    return;
  }
  if (group_border) { selection.selectGroundAndBorders(map, entry.getPosition(), true); return; }
  Services::Selection::SelectionService::BatchScope batch(selection);
  selection.clear();
  selection.addEntity(entry);
}

bool shouldPreserveContextSelection(
    const Services::Selection::SelectionService &selection,
    const Domain::Position &target_pos, const SelectionEntry &entry, int mods) {
  if (entry.isValid() && selection.isSelected(entry.id)) return true;
  if (!selection.hasSelectionAt(target_pos)) return false;
  return !entry.isValid() || (mods & (GLFW_MOD_CONTROL | GLFW_MOD_SHIFT)) != 0;
}

bool brushOwnsDirtyNotification(const Brushes::BrushController *brush_ctrl) {
  return brush_ctrl && brush_ctrl->usesPreciseMutationNotifications();
}

} // namespace

MapInputController::MapInputController(Domain::SelectionSettings &settings,
                                       Services::ClientDataService *client_data)
    : settings_(settings), client_data_(client_data),
      magic_wand_preview_cache_(std::make_unique<MagicWandPreviewCache>()) {
  ensureCorrectStrategy();
}

MapInputController::~MapInputController() = default;

void MapInputController::ensureCorrectStrategy(const EditorSession *session) {
  auto *effective_client =
      client_data_ ? client_data_ : (session ? session->getClientData() : nullptr);
  const bool want_pixel_perfect =
      settings_.use_pixel_perfect && (effective_client != nullptr);
  if (!current_strategy_ || want_pixel_perfect != strategy_is_pixel_perfect_ ||
      effective_client != strategy_client_data_) {
    if (want_pixel_perfect) current_strategy_ = std::make_unique<PixelPerfectSelectionStrategy>(effective_client);
    else current_strategy_ = std::make_unique<SmartSelectionStrategy>(effective_client);
    strategy_is_pixel_perfect_ = want_pixel_perfect;
    strategy_client_data_ = effective_client;
  }
}

void MapInputController::setClientDataService(Services::ClientDataService *client_data) {
  client_data_ = client_data;
  current_strategy_.reset();
  clearMagicWandPreview();
  ensureCorrectStrategy();
}
void MapInputController::setSpriteManager(Services::SpriteManager *sprite_manager) noexcept {
  sprite_manager_ = sprite_manager;
  clearMagicWandPreview();
}
SelectionPickContext MapInputController::buildPickContext(
    const Domain::Position &pos, float zoom, int64_t anim_time_ms,
    bool allow_lazy_decode, const EditorSession *session) const {
  SelectionPickContext ctx{};
  ctx.view_settings = view_settings_;
  ctx.selection_settings = &settings_;
  ctx.sprite_manager = sprite_manager_;
  ctx.current_floor = pos.z;
  ctx.zoom = (zoom > 0.0f) ? zoom : (view_settings_ ? view_settings_->zoom : 1.0f);
  ctx.anim_time_ms = (anim_time_ms != 0) ? anim_time_ms : last_item_anim_ms_;
  ctx.anim_creature_ms = (anim_time_ms != 0) ? anim_time_ms : last_creature_anim_ms_;
  ctx.allow_lazy_decode = allow_lazy_decode;
  ctx.map_mutation_epoch = session ? session->getMapMutationEpoch() : 0;
  return ctx;
}

void MapInputController::onLeftClick(const Domain::Position &pos, int mods,
                                     const glm::vec2 &pixel_offset,
                                     EditorSession *session, float zoom,
                                     int64_t anim_time_ms) {
  if (!session) return;

  auto *map = session->getMap();
  auto &selection = session->getSelectionService();
  const auto *client = client_data_ ? client_data_ : session->getClientData();
  const auto *view = view_settings_ ? view_settings_ : session->getViewSettings();

  // Ctrl+Alt+Click: smart pick brush using active strategy (PP-9).
  if ((mods & GLFW_MOD_CONTROL) && (mods & GLFW_MOD_ALT) && brush_controller_ &&
      map) {
    ensureCorrectStrategy(session);
    const auto entry = current_strategy_->selectAt(
        map, pos, pixel_offset, buildPickContext(pos, zoom, anim_time_ms, true, session));
    const Domain::Position target = entry.isValid() ? entry.getPosition() : pos;
    const Domain::Item *preferred = resolveMutableItem(map, entry);
    if (const auto *tile = map->getTile(target);
        tile && brush_controller_->selectBrushFromTile(
                    *tile, Brushes::BrushPickMode::Smart, preferred)) {
      return;
    }
  }

  // Brush mode: never fall through to selection if click is rejected.
  if (brush_controller_ && brush_controller_->hasBrush()) {
    applySingleBrushClick(pos, mods, session);
    return;
  }

  if (!map) return;

  const bool show_all = view ? view->show_all_floors : true;
  const auto vis_mode = view ? view->floor_visibility_mode
                             : Core::FloorVisibilityMode::ClientVisible;
  if ((mods & GLFW_MOD_CONTROL) && (mods & GLFW_MOD_SHIFT)) {
    const bool selected = hasSelectionInTileStack(
        map, selection, pos, settings_.floor_scope, settings_.compensated,
        show_all, client, vis_mode);
    selectTileStackAcrossFloors(map, selection, pos, settings_.floor_scope,
        selected ? SelectionOperationMode::Subtract : SelectionOperationMode::Add,
        settings_.compensated, show_all, view, client, vis_mode);
    return;
  }
  if (mods & GLFW_MOD_SHIFT) {
    selectTileStackAcrossFloors(map, selection, pos, settings_.floor_scope,
        SelectionOperationMode::Replace, settings_.compensated, show_all, view, client, vis_mode);
    return;
  }
  ensureCorrectStrategy(session);
  const auto entry = current_strategy_->selectAt(
      map, pos, pixel_offset, buildPickContext(pos, zoom, anim_time_ms, true, session));
  if (!entry.isValid()) {
    if (!(mods & GLFW_MOD_CONTROL)) {
      if (findSelectedLowerFloorTile(selection, pos, view).has_value()) return;
      selection.clear();
    }
    return;
  }

  applySingleEntrySelection(selection, map, entry,
                            (mods & GLFW_MOD_CONTROL) != 0,
                            settings_.border_is_ground, client);
}

bool MapInputController::isSomethingSelectedAt(const Domain::Position &pos,
                                               const glm::vec2 &pixel_offset,
                                               EditorSession *session,
                                               float zoom,
                                               int64_t anim_time_ms) {
  if (!session || !session->getMap()) return false;
  ensureCorrectStrategy(session);
  const auto entry = current_strategy_->selectAt(
      session->getMap(), pos, pixel_offset,
      buildPickContext(pos, zoom, anim_time_ms, true, session));
  const auto &selection = session->getSelectionService();
  if (entry.isValid() && selection.isSelected(entry.id)) return true;
  if (!strategy_is_pixel_perfect_ && selection.hasSelectionAt(pos)) return true;
  const auto *view = view_settings_ ? view_settings_ : session->getViewSettings();
  return !entry.isValid() &&
         findSelectedLowerFloorTile(selection, pos, view).has_value();
}

bool MapInputController::applySingleBrushClick(const Domain::Position &pos,
                                               int mods,
                                               EditorSession *session) {
  const auto modifiers = static_cast<uint32_t>(mods);
  const bool erase_mode = (mods & GLFW_MOD_CONTROL) != 0;
  const auto *brush = brush_controller_->getCurrentBrush();
  const bool applied = erase_mode
                           ? brush_controller_->eraseBrush(pos, modifiers)
                           : brush_controller_->applyBrush(pos, modifiers);
  if (!erase_mode && brush && brush->getType() == Brushes::BrushType::HouseExit &&
      notify_callback_) {
    const auto *hb = static_cast<const Brushes::HouseExitBrush *>(brush);
    if (applied) {
      notify_callback_(static_cast<int>(MapOperationHandler::NotificationType::Success),
                       std::format("Set house #{} exit to ({}, {}, {}).", hb->getHouseId(), pos.x, pos.y, pos.z));
    } else if (const Domain::ChunkedMap *map = session ? session->getMap() : nullptr) {
      const auto reason = hb->diagnoseDraw(*map, pos);
      if (reason != Brushes::HouseExitRejectReason::None) {
        notify_callback_(static_cast<int>(MapOperationHandler::NotificationType::Warning),
                         Brushes::HouseExitBrush::rejectReasonMessage(reason));
      }
    }
  }
  if (applied) {
    if (!erase_mode && brush && brush->getType() == Brushes::BrushType::Spawn && view_settings_) {
      view_settings_->show_spawns = true;
    }
    if (!brushOwnsDirtyNotification(brush_controller_)) session->setModified(true);
    return true;
  }
  return false;
}

void MapInputController::onLeftDragStart(const Domain::Position &pos, int mods,
                                         EditorSession *session) {
  if (!session) return;

  if (brush_controller_ && brush_controller_->hasBrush()) {
    const auto modifiers = static_cast<uint32_t>(mods);
    const bool erase_mode = (mods & GLFW_MOD_CONTROL) != 0;
    if (const auto *brush = brush_controller_->getCurrentBrush(); brush && !brush->isDraggable()) {
      applySingleBrushClick(pos, mods, session);
      return;
    }
    is_brush_dragging_ = true;
    last_brush_pos_ = pos;
    brush_controller_->beginStroke(modifiers, erase_mode);
    brush_controller_->continueStroke(pos);
    if (!brushOwnsDirtyNotification(brush_controller_)) session->setModified(true);
    return;
  }

  is_dragging_ = true;
  drag_start_pos_ = pos;
  hover_target_ = HoverTargetInfo::invalid();
}

void MapInputController::onLeftDragEnd(const Domain::Position &pos,
                                       EditorSession *session,
                                       std::optional<int> release_mods) {
  if (is_brush_dragging_) {
    is_brush_dragging_ = false;
    if (brush_controller_) {
      if (pos != last_brush_pos_) { last_brush_pos_ = pos; brush_controller_->continueStroke(pos); }
      const bool placedSpawn =
          !brush_controller_->isStrokeEraseMode() &&
          brush_controller_->getCurrentBrush() &&
          brush_controller_->getCurrentBrush()->getType() == Brushes::BrushType::Spawn;
      if (release_mods.has_value())
        brush_controller_->endStroke(static_cast<uint32_t>(*release_mods), (*release_mods & GLFW_MOD_CONTROL) != 0);
      else
        brush_controller_->endStroke();
      if (placedSpawn && view_settings_) view_settings_->show_spawns = true;
    }
    return;
  }
  if (!session || !is_dragging_) return;

  is_dragging_ = false;
  auto &selection = session->getSelectionService();
  auto *map = session->getMap();
  if (!map || selection.isEmpty()) return;

  const int32_t dx = pos.x - drag_start_pos_.x;
  const int32_t dy = pos.y - drag_start_pos_.y;
  const int16_t dz = static_cast<int16_t>(pos.z - drag_start_pos_.z);
  if (dx == 0 && dy == 0 && dz == 0) return;

  Brushes::BrushSystem *bs = brush_system_ ? brush_system_ : session->getBrushSystem();
  std::vector<Domain::Position> affected_tiles;
  Services::MapEditingService::MoveOptions opts{};
  opts.merge_move = settings_.merge_move;
  const bool auto_border_enabled = bs != nullptr && bs->getSettingsService().getAutoBorder();
  opts.borderize_drag = settings_.borderize_drag && auto_border_enabled;
  opts.borderize_drag_threshold = settings_.borderize_drag_threshold;
  if (opts.borderize_drag) {
    opts.on_borderize_tiles = [map, bs](const std::vector<Domain::Position> &t) {
      SelectionActions::borderizeTiles(*map, *bs, t);
    };
  }
  opts.out_affected_tiles = &affected_tiles;

  Services::MapEditingService editing_service;
  if (editing_service.moveItems(map, selection, session->getHistoryManager(),
                                dx, dy, dz, opts)) {
    if (!affected_tiles.empty()) {
      session->notifyTilesMutated(affected_tiles);
    } else {
      session->setModified(true);
    }
  }
}

void MapInputController::onRightClick(const Domain::Position &pos, int mods,
                                      const glm::vec2 &pixel_offset,
                                      EditorSession *session, float zoom,
                                      int64_t anim_time_ms) {
  if (!session) return;
  if (brush_controller_ && brush_controller_->hasBrush()) {
    brush_controller_->clearBrush();
  }

  auto *map = session->getMap();
  auto &selection = session->getSelectionService();
  const auto *client = client_data_ ? client_data_ : session->getClientData();

  Domain::Position target_pos = pos;
  if (map) {
    ensureCorrectStrategy(session);
    const auto entry = current_strategy_->selectAt(
        map, pos, pixel_offset, buildPickContext(pos, zoom, anim_time_ms, true, session));
    if (entry.isValid()) target_pos = entry.getPosition();
    else if (auto lower = findSelectedLowerFloorTile(
                 selection, pos,
                 view_settings_ ? view_settings_ : session->getViewSettings())) {
      target_pos = *lower;
    }

    if (!shouldPreserveContextSelection(selection, target_pos, entry, mods)) {
      if (!entry.isValid()) {
        selection.clear();
      } else {
        applySingleEntrySelection(selection, map, entry, false,
                                  settings_.border_is_ground, client);
        spdlog::debug("[INPUT] Right-click context selected {} at ({}, {}, {})",
                      entityTypeToString(entry.getType()), target_pos.x,
                      target_pos.y, target_pos.z);
      }
    }
  } else {
    selection.clear();
  }

  context_menu_pos_ = target_pos;
  show_context_menu_ = true;
}

void MapInputController::onDoubleClick(const Domain::Position &pos,
                                       const glm::vec2 &pixel_offset,
                                       EditorSession *session, float zoom,
                                       int64_t anim_time_ms) {
  if (!session || hasBrush()) return;
  auto *map = session->getMap();
  if (!map) return;

  ensureCorrectStrategy(session);
  const auto entry = current_strategy_->selectAt(
      map, pos, pixel_offset, buildPickContext(pos, zoom, anim_time_ms, true, session));
  if (!entry.isValid()) return;

  const Domain::Position target_pos = entry.getPosition();
  Domain::Tile *tile = map->getTile(target_pos);
  if (!tile) return;

  const auto *client = client_data_ ? client_data_ : session->getClientData();
  applySingleEntrySelection(session->getSelectionService(), map, entry, false,
                            settings_.border_is_ground, client);

  switch (entry.getType()) {
  case EntityType::Spawn:
    if (auto *s = tile->getSpawn(); s && open_spawn_properties_callback_) open_spawn_properties_callback_(s, target_pos);
    break;
  case EntityType::Creature:
    if (auto *c = tile->getCreature(); c && open_creature_properties_callback_) open_creature_properties_callback_(c, c->name, target_pos);
    break;
  case EntityType::Ground:
    if (auto *g = tile->getGround(); g && open_item_properties_callback_) open_item_properties_callback_(g);
    break;
  case EntityType::Item:
    if (auto *it = tile->getItem(entry.getStackIndex()); it && open_item_properties_callback_) open_item_properties_callback_(it);
    break;
  }
}

void MapInputController::applyBoxSelection(const Domain::Position &start_tile,
                                           const Domain::Position &end_tile,
                                           SelectionOperationMode mode,
                                           EditorSession *session) {
  if (!session || !session->getMap()) return;
  const auto *view = view_settings_ ? view_settings_ : session->getViewSettings();
  const auto *client = client_data_ ? client_data_ : session->getClientData();
  selectBoxRegion(session->getMap(), session->getSelectionService(),
                  start_tile.x, start_tile.y, end_tile.x, end_tile.y,
                  start_tile.z, &settings_, mode, view, client);
}

size_t MapInputController::onMagicWandClick(
    const Domain::ICoordinateTransformer &camera, const Domain::Position &pos,
    const glm::vec2 &pixel_offset, int mods, EditorSession *session,
    int64_t anim_time_ms) {
  if (!session || !session->getMap()) return 0;
  if (brush_controller_ && brush_controller_->hasBrush()) brush_controller_->clearBrush();
  ensureCorrectStrategy(session);
  const auto pick_ctx = buildPickContext(pos, camera.getZoom(), anim_time_ms, true, session);
  const auto mode = (settings_.magic_wand_mode == static_cast<int>(Domain::MagicWandMode::Neighbour))
                        ? Domain::MagicWandMode::Neighbour : Domain::MagicWandMode::Viewport;
  Brushes::BrushSystem *bs = brush_system_ ? brush_system_ : session->getBrushSystem();
  return MagicWandSelector::select(session->getMap(), session->getSelectionService(), *current_strategy_,
      camera, pos, pixel_offset, pick_ctx, mode, (mods & GLFW_MOD_CONTROL) != 0,
      bs ? &bs->getRegistry() : nullptr, client_data_ ? client_data_ : session->getClientData(),
      settings_.magic_wand_constrain_to_room);
}
void MapInputController::updateMagicWandPreview(
    const Domain::ICoordinateTransformer &camera, const Domain::Position &pos,
    const glm::vec2 &pixel_offset, bool additive, EditorSession *session,
    int64_t anim_time_ms) {
  if (!session || !session->getMap() || !magic_wand_preview_cache_) {
    clearMagicWandPreview();
    return;
  }
  ensureCorrectStrategy(session);
  auto pick_ctx = buildPickContext(pos, camera.getZoom(), anim_time_ms, false, session);
  pick_ctx.build_hover_hatch = settings_.hover_highlight_hatch;
  const auto mode = (settings_.magic_wand_mode == static_cast<int>(Domain::MagicWandMode::Neighbour))
                        ? Domain::MagicWandMode::Neighbour : Domain::MagicWandMode::Viewport;
  Brushes::BrushSystem *bs = brush_system_ ? brush_system_ : session->getBrushSystem();
  MagicWandSelector::computePreview(session->getMap(), *current_strategy_, camera, pos, pixel_offset,
      pick_ctx, mode, additive, bs ? &bs->getRegistry() : nullptr,
      client_data_ ? client_data_ : session->getClientData(),
      settings_.magic_wand_constrain_to_room, *magic_wand_preview_cache_);
}

void MapInputController::clearMagicWandPreview() noexcept { if (magic_wand_preview_cache_) magic_wand_preview_cache_->clear(); }
const MagicWandPreview *MapInputController::getMagicWandPreview() const noexcept { return magic_wand_preview_cache_ ? &magic_wand_preview_cache_->preview : nullptr; }
void MapInputController::cancelActiveDrag(EditorSession *session) {
  if (is_brush_dragging_) { is_brush_dragging_ = false; if (brush_controller_) brush_controller_->cancelStroke(); }
  if (is_dragging_) { is_dragging_ = false; if (session) session->getPreviewService().clearPreview(); }
}
void MapInputController::resetInputState(EditorSession *session) {
  cancelActiveDrag(session);
  show_context_menu_ = false;
  hover_target_ = HoverTargetInfo::invalid();
  clearMagicWandPreview();
}
void MapInputController::updateHoverTarget(const Domain::Position &pos, const glm::vec2 &pixel_offset,
                                           EditorSession *session, float zoom, int64_t anim_time_ms) {
  if (!session || !session->getMap() || !settings_.hover_highlight || hasBrush() || is_dragging_ || is_brush_dragging_) {
    hover_target_ = HoverTargetInfo::invalid(); return;
  }
  ensureCorrectStrategy(session);
  hover_target_ = current_strategy_->pickHoverTarget(session->getMap(), pos, pixel_offset, buildPickContext(pos, zoom, anim_time_ms, false, session));
}
void MapInputController::onMouseMove(const Domain::Position &pos, EditorSession *session) {
  if (!is_brush_dragging_ || !brush_controller_ || !session || pos == last_brush_pos_) return;
  last_brush_pos_ = pos;
  brush_controller_->continueStroke(pos);
  if (!brushOwnsDirtyNotification(brush_controller_)) session->setModified(true);
}
bool MapInputController::hasBrush() const { return brush_controller_ && brush_controller_->hasBrush(); }
bool MapInputController::toggleSelectionTool() { return brush_controller_ && brush_controller_->toggleSelectionTool(); }

} // namespace MapEditor::AppLogic
