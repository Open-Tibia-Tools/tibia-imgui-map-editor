#include "MapInputController.h"
#include "Application/EditorSession.h"
#include "Application/MapOperationHandler.h"
#include "Application/Selection/BucketRegionPreview.h"
#include "Application/Selection/MagicWandSelector.h"
#include "Application/Selection/SelectionActions.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Services/Map/MapEditingService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <format>
#include <vector>

namespace MapEditor::AppLogic {

namespace {

bool brushOwnsDirtyNotification(const Brushes::BrushController *brush_ctrl) {
  return brush_ctrl && brush_ctrl->usesPreciseMutationNotifications();
}

} // namespace

bool MapInputController::applySingleBrushClick(const Domain::Position &pos,
                                               int mods,
                                               EditorSession *session) {
  const auto modifiers = static_cast<uint32_t>(mods);
  const bool erase_mode = (mods & GLFW_MOD_CONTROL) != 0;
  const auto *brush = brush_controller_->getCurrentBrush();
  const bool applied = erase_mode
                           ? brush_controller_->eraseBrush(pos, modifiers)
                           : brush_controller_->applyBrush(pos, modifiers);

  if (!erase_mode && brush && notify_callback_) {
    if (brush->getType() == Brushes::BrushType::HouseExit) {
      const auto *hb = static_cast<const Brushes::HouseExitBrush *>(brush);
      const Domain::ChunkedMap *map = session ? session->getMap() : nullptr;
      if (applied) {
        const uint32_t hid = hb->getHouseId();
        const auto *house = map ? map->getHouse(hid) : nullptr;
        const std::string msg =
            (house && !house->name.empty())
                ? std::format("Set house #{} ({}) exit to ({}, {}, {}).", hid,
                              house->name, pos.x, pos.y, pos.z)
                : std::format("Set house #{} exit to ({}, {}, {}).", hid,
                              pos.x, pos.y, pos.z);
        notify_callback_(
            static_cast<int>(MapOperationHandler::NotificationType::Success),
            msg);
      } else if (map) {
        const auto reason = hb->diagnoseDraw(*map, pos);
        if (reason != Brushes::HouseExitRejectReason::None) {
          notify_callback_(
              static_cast<int>(MapOperationHandler::NotificationType::Warning),
              Brushes::HouseExitBrush::rejectReasonMessage(reason));
        }
      }
    } else if (brush->getType() == Brushes::BrushType::TownTemple && !applied) {
      notify_callback_(
          static_cast<int>(MapOperationHandler::NotificationType::Warning),
          "Cannot set temple position here: tile must have ground.");
    }
  }

  if (applied) {
    if (!erase_mode && brush &&
        brush->getType() == Brushes::BrushType::Spawn && view_settings_) {
      view_settings_->show_spawns = true;
    }
    if (!brushOwnsDirtyNotification(brush_controller_)) {
      session->setModified(true);
    }
    return true;
  }
  return false;
}

void MapInputController::onLeftDragStart(const Domain::Position &pos, int mods,
                                         EditorSession *session) {
  if (!session) return;

  if (brush_controller_ && brush_controller_->hasBrush()) {
    const auto *brush = brush_controller_->getCurrentBrush();
    const auto modifiers = static_cast<uint32_t>(mods);
    const bool erase_mode = (mods & GLFW_MOD_CONTROL) != 0;
    const bool allow_non_draggable_erase =
        erase_mode && brush && brush->getType() == Brushes::BrushType::Doodad;
    if (const auto *brush_chk = brush;
        brush_chk && !brush_chk->isDraggable() && !allow_non_draggable_erase) {
      applySingleBrushClick(pos, mods, session);
      return;
    }
    is_brush_dragging_ = true;
    last_brush_pos_ = pos;
    brush_controller_->beginStroke(modifiers, erase_mode);
    brush_controller_->continueStroke(pos);
    if (!brushOwnsDirtyNotification(brush_controller_)) {
      session->setModified(true);
    }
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
      if (pos != last_brush_pos_) {
        last_brush_pos_ = pos;
        brush_controller_->continueStroke(pos);
      }
      const bool is_spawn_brush =
          brush_controller_->getCurrentBrush() &&
          brush_controller_->getCurrentBrush()->getType() ==
              Brushes::BrushType::Spawn;
      const bool was_erase = brush_controller_->isStrokeEraseMode();
      const bool release_erase =
          release_mods.has_value()
              ? ((*release_mods & GLFW_MOD_CONTROL) != 0)
              : was_erase;
      const bool committed =
          release_mods.has_value()
              ? brush_controller_->endStroke(
                    static_cast<uint32_t>(*release_mods), release_erase)
              : brush_controller_->endStroke();
      if (committed && is_spawn_brush && !was_erase && !release_erase &&
          view_settings_) {
        view_settings_->show_spawns = true;
      }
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

  Brushes::BrushSystem *bs =
      brush_system_ ? brush_system_ : session->getBrushSystem();
  std::vector<Domain::Position> affected_tiles;
  Services::MapEditingService::MoveOptions opts{};
  opts.merge_move = settings_.merge_move;
  opts.brush_registry = bs ? &bs->getRegistry() : nullptr;
  const bool auto_border_enabled =
      bs != nullptr && bs->getSettingsService().getAutoBorder();
  opts.borderize_drag = settings_.borderize_drag && auto_border_enabled;
  opts.borderize_drag_threshold = settings_.borderize_drag_threshold;
  if (opts.borderize_drag) {
    const auto *client = client_data_ ? client_data_ : session->getClientData();
    bool selection_has_ground = false;
    for (const auto &entry : selection.getAllEntries()) {
      if (entry.getType() == Domain::Selection::EntityType::Ground) {
        selection_has_ground = true;
        break;
      }
      if (entry.getType() == Domain::Selection::EntityType::Item) {
        const Domain::Tile *tile = map->getTile(entry.getPosition());
        const Domain::Item *item =
            tile ? tile->getItem(entry.getStackIndex()) : nullptr;
        if (!item) continue;
        const Domain::ItemType *type = item->getType();
        if (!type && client) {
          type = client->getItemTypeByServerId(item->getServerId());
        }
        if (type && type->isGround()) {
          selection_has_ground = true;
          break;
        }
      }
    }
    opts.on_borderize_tiles = [map, bs, selection_has_ground](
                                  const std::vector<Domain::Position> &t) {
      SelectionActions::borderizeTiles(*map, *bs, t, nullptr, true, true,
                                       selection_has_ground);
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

void MapInputController::onMouseMove(const Domain::Position &pos,
                                     EditorSession *session,
                                     std::optional<int> live_mods) {
  if (!is_brush_dragging_ || !brush_controller_ || !session) {
    return;
  }
  if (live_mods.has_value()) {
    brush_controller_->updateStrokeModifiers(
        static_cast<uint32_t>(*live_mods));
  }
  if (pos == last_brush_pos_) {
    return;
  }
  last_brush_pos_ = pos;
  brush_controller_->continueStroke(pos);
  if (!brushOwnsDirtyNotification(brush_controller_)) {
    session->setModified(true);
  }
}

void MapInputController::clearMagicWandPreview() noexcept {
  wand_call_cache_key_.valid = false;
  if (magic_wand_preview_cache_) magic_wand_preview_cache_->clear();
}

const MagicWandPreview *
MapInputController::getMagicWandPreview() const noexcept {
  return magic_wand_preview_cache_ ? &magic_wand_preview_cache_->preview
                                   : nullptr;
}

void MapInputController::updateBucketPreview(
    const Domain::ICoordinateTransformer &camera, const Domain::Position &pos,
    bool ignore_room_walls, bool erase_mode, EditorSession *session,
    int64_t anim_item_ms, int64_t anim_creature_ms,
    std::optional<glm::vec2> pixel_offset) {
  if (!session || !session->getMap() || !bucket_preview_cache_ ||
      !brush_controller_ || !brush_controller_->isBucketModeActive() ||
      !brush_controller_->getCurrentBrush() ||
      !brush_controller_->canUseBucketForCurrentBrush()) {
    clearBucketPreview();
    return;
  }

  Brushes::BrushSystem *bs =
      brush_system_ ? brush_system_ : session->getBrushSystem();
  const Brushes::BrushRegistry *reg =
      bs ? &bs->getRegistry() : brush_controller_->getBrushRegistry();
  if (!reg) {
    clearBucketPreview();
    return;
  }

  const auto &selection = session->getSelectionService();
  uint64_t sel_rev = 0;
  std::span<const Domain::Position> sel_mask;
  if (!selection.isEmpty()) {
    sel_rev = selection.getRevision();
    if (!bucket_sel_cache_valid_ || bucket_sel_cache_rev_ != sel_rev) {
      bucket_sel_cache_positions_ =
          Services::Map::Fill::normalizeSelectionMask(selection.getPositions());
      bucket_sel_cache_rev_ = sel_rev;
      bucket_sel_cache_valid_ = true;
    }
    if (Services::Map::Fill::isCursorInsideSelectionMask(
            pos, bucket_sel_cache_positions_)) {
      sel_mask = bucket_sel_cache_positions_;
    }
  } else {
    bucket_sel_cache_valid_ = false;
    bucket_sel_cache_positions_.clear();
  }

  BucketPreviewRequest req;
  req.map = session->getMap();
  req.map_mutation_epoch = session->getMapMutationEpoch();
  req.registry = reg;
  req.brush_settings = brush_controller_->getBrushSettingsService();
  req.client_data = client_data_ ? client_data_ : session->getClientData();
  req.sprite_manager = sprite_manager_;
  req.view_settings = view_settings_ ? view_settings_ : session->getViewSettings();
  req.brush = brush_controller_->getCurrentBrush();
  req.cursor_pos = pos;
  req.viewport_bounds = MagicWandSelector::computeViewportBounds(camera, pos.z);
  req.active_floor = pos.z;
  req.zoom = camera.getZoom();
  req.anim_item_ms = (anim_item_ms != 0) ? anim_item_ms : last_item_anim_ms_;
  req.anim_creature_ms =
      (anim_creature_ms != 0) ? anim_creature_ms : last_creature_anim_ms_;
  req.ignore_room_walls = ignore_room_walls;
  req.erase_mode = erase_mode;
  uint16_t hovered_border_id = 0;
  if (pixel_offset.has_value() && sel_mask.empty() &&
      settings_.use_pixel_perfect &&
      req.brush->getType() == Brushes::BrushType::Ground && req.zoom > 0.0f) {
    const auto *tile = req.map->getTile(pos);
    bool has_reg_border = false;
    if (tile) {
      for (const auto &it : tile->getItems()) {
        if (it && reg->isRegisteredBorderItem(
                      static_cast<uint16_t>(it->getServerId()))) {
          has_reg_border = true;
          break;
        }
      }
    }
    if (has_reg_border) {
      const uint16_t picked = pickPixelPerfectHoveredItemId(
          pos, *pixel_offset, session, req.zoom, req.anim_item_ms);
      if (picked != 0 && reg->isRegisteredBorderItem(picked)) {
        hovered_border_id = picked;
      }
    }
  }
  req.hovered_item_id = hovered_border_id;
  req.build_hatch = settings_.bucket_preview_hatch;
  req.extract_cpu_segments = !gpu_silhouette_enabled_;
  req.selection_revision = sel_rev;
  req.selection_mask = sel_mask;

  BucketRegionPreview::update(req, *bucket_preview_cache_);
  const auto &pv = bucket_preview_cache_->preview;
  if (!pv.badge_text.empty()) {
    brush_controller_->setBucketCursorHint(Core::CanvasCursorSpec{
        .kind = pv.outside_selection_mask ? Core::CanvasCursorKind::NotAllowed
                                          : Core::CanvasCursorKind::Bucket,
        .badgeText = pv.badge_text,
        .badgeAccentArgb = pv.badge_accent_argb});
  } else {
    brush_controller_->clearBucketCursorHint();
  }
}

void MapInputController::clearBucketPreview() noexcept {
  bucket_sel_cache_valid_ = false;
  bucket_sel_cache_positions_.clear();
  if (bucket_preview_cache_) bucket_preview_cache_->clear();
  if (brush_controller_) brush_controller_->clearBucketCursorHint();
}

const BucketPreviewData *
MapInputController::getBucketPreview() const noexcept {
  return bucket_preview_cache_ ? &bucket_preview_cache_->preview : nullptr;
}

} // namespace MapEditor::AppLogic
