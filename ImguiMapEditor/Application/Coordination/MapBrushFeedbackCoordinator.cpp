#include "Application/Coordination/MapBrushFeedbackCoordinator.h"
#include "Rendering/Selection/BucketRegionPreview.h"
#include "Rendering/Selection/MagicWandSelector.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Core/CanvasToolTypes.h"
#include "Core/IEditorSessionView.h"
#include "Core/KeyCodes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Services/Map/MapEditingService.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionActions.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include <spdlog/spdlog.h>
#include <span>

namespace MapEditor::AppLogic {

using Rendering::BucketPreviewRequest;
using Rendering::BucketRegionPreview;
using Rendering::BucketRegionPreviewCache;
using Rendering::MagicWandSelector;
using Services::Selection::BucketPreviewData;
using Services::Selection::SelectionActions;

namespace {

bool brushOwnsDirtyNotification(const Brushes::BrushController *brush_ctrl) {
  return brush_ctrl && brush_ctrl->usesPreciseMutationNotifications();
}

} // namespace

MapBrushFeedbackCoordinator::MapBrushFeedbackCoordinator()
    : bucket_preview_cache_(std::make_unique<BucketRegionPreviewCache>()) {}

MapBrushFeedbackCoordinator::~MapBrushFeedbackCoordinator() = default;

bool MapBrushFeedbackCoordinator::applySingleBrushClick(
    const Context &ctx, const Domain::Position &pos, int mods,
    Core::IMapDocumentView *document) {
  if (!ctx.brush_controller) {
    return false;
  }

  const auto modifiers = static_cast<uint32_t>(mods);
  const bool erase_mode = Core::hasMod(mods, Core::KeyMod::Control);
  const auto *brush = ctx.brush_controller->getCurrentBrush();
  const bool applied = erase_mode
                           ? ctx.brush_controller->eraseBrush(pos, modifiers)
                           : ctx.brush_controller->applyBrush(pos, modifiers);

  if (!erase_mode && brush) {
    if (brush->getType() == Brushes::BrushType::HouseExit) {
      const auto *hb = static_cast<const Brushes::HouseExitBrush *>(brush);
      const Domain::ChunkedMap *map = document ? document->getMap() : nullptr;
      if (applied) {
        const uint32_t hid = hb->getHouseId();
        const auto *house = map ? map->getHouse(hid) : nullptr;
        if (house && !house->name.empty()) {
          spdlog::info("Set house #{} ({}) exit to ({}, {}, {}).", hid,
                       house->name, pos.x, pos.y, pos.z);
        } else {
          spdlog::info("Set house #{} exit to ({}, {}, {}).", hid, pos.x,
                       pos.y, pos.z);
        }
      } else if (map) {
        const auto reason = hb->diagnoseDraw(*map, pos);
        if (reason != Brushes::HouseExitRejectReason::None) {
          spdlog::warn("{}", Brushes::HouseExitBrush::rejectReasonMessage(reason));
        }
      }
    } else if (brush->getType() == Brushes::BrushType::TownTemple && !applied) {
      spdlog::warn("Cannot set temple position here: tile must have ground.");
    }
  }

  if (applied) {
    if (!erase_mode && brush &&
        brush->getType() == Brushes::BrushType::Spawn && ctx.view_settings) {
      ctx.view_settings->show_spawns = true;
    }
    if (!brushOwnsDirtyNotification(ctx.brush_controller) && document) {
      document->setModified(true);
    }
    return true;
  }
  return false;
}

MapBrushFeedbackCoordinator::DragStartKind
MapBrushFeedbackCoordinator::beginDrag(const Context &ctx,
                                       const Domain::Position &pos, int mods,
                                       Core::IMapDocumentView *document) {
  if (!document) {
    return DragStartKind::None;
  }

  if (ctx.brush_controller && ctx.brush_controller->hasBrush()) {
    const auto *brush = ctx.brush_controller->getCurrentBrush();
    const auto modifiers = static_cast<uint32_t>(mods);
    const bool erase_mode = Core::hasMod(mods, Core::KeyMod::Control);
    const bool allow_non_draggable_erase =
        erase_mode && brush &&
        brush->getType() != Brushes::BrushType::TownTemple;
    if (brush && !brush->isDraggable() && !allow_non_draggable_erase) {
      applySingleBrushClick(ctx, pos, mods, document);
      return DragStartKind::BrushClick;
    }
    is_brush_dragging_ = true;
    last_brush_pos_ = pos;
    ctx.brush_controller->beginStroke(modifiers, erase_mode);
    ctx.brush_controller->continueStroke(pos);
    if (!brushOwnsDirtyNotification(ctx.brush_controller)) {
      document->setModified(true);
    }
    return DragStartKind::BrushStroke;
  }

  is_dragging_ = true;
  drag_start_pos_ = pos;
  return DragStartKind::SelectionDrag;
}

void MapBrushFeedbackCoordinator::continueBrushDrag(
    const Context &ctx, const Domain::Position &pos,
    Core::IMapDocumentView *document, std::optional<int> live_mods) {
  if (!is_brush_dragging_ || !ctx.brush_controller || !document) {
    return;
  }
  if (live_mods.has_value()) {
    ctx.brush_controller->updateStrokeModifiers(
        static_cast<uint32_t>(*live_mods));
  }
  if (pos == last_brush_pos_) {
    return;
  }
  last_brush_pos_ = pos;
  ctx.brush_controller->continueStroke(pos);
  if (!brushOwnsDirtyNotification(ctx.brush_controller)) {
    document->setModified(true);
  }
}

void MapBrushFeedbackCoordinator::endDrag(const Context &ctx,
                                          const Domain::Position &pos,
                                          Core::IEditorSessionView *session,
                                          std::optional<int> release_mods) {
  if (is_brush_dragging_) {
    is_brush_dragging_ = false;
    if (ctx.brush_controller) {
      if (pos != last_brush_pos_) {
        last_brush_pos_ = pos;
        ctx.brush_controller->continueStroke(pos);
      }
      const bool is_spawn_brush =
          ctx.brush_controller->getCurrentBrush() &&
          ctx.brush_controller->getCurrentBrush()->getType() ==
              Brushes::BrushType::Spawn;
      const bool was_erase = ctx.brush_controller->isStrokeEraseMode();
      const bool release_erase =
          release_mods.has_value()
              ? Core::hasMod(*release_mods, Core::KeyMod::Control)
              : was_erase;
      const bool committed =
          release_mods.has_value()
              ? ctx.brush_controller->endStroke(release_erase)
              : ctx.brush_controller->endStroke();
      if (committed && is_spawn_brush && !was_erase && !release_erase &&
          ctx.view_settings) {
        ctx.view_settings->show_spawns = true;
      }
    }
    return;
  }

  if (!session || !is_dragging_) {
    return;
  }

  is_dragging_ = false;
  auto &selection = session->getSelectionService();
  auto *map = session->getMap();
  if (!map || selection.isEmpty()) {
    return;
  }

  const int32_t dx = pos.x - drag_start_pos_.x;
  const int32_t dy = pos.y - drag_start_pos_.y;
  const int16_t dz = static_cast<int16_t>(pos.z - drag_start_pos_.z);
  if (dx == 0 && dy == 0 && dz == 0) {
    return;
  }

  const Domain::SelectionSettings default_settings{};
  const auto &settings =
      ctx.selection_settings ? *ctx.selection_settings : default_settings;

  Brushes::BrushSystem *bs =
      ctx.brush_system ? ctx.brush_system : session->getBrushSystem();
  std::vector<Domain::Position> affected_tiles;
  Services::MapEditingService::MoveOptions opts{};
  opts.merge_move = settings.merge_move;
  opts.brush_registry = bs ? &bs->getRegistry() : nullptr;
  const bool auto_border_enabled =
      bs != nullptr && bs->getSettingsService().getAutoBorder();
  opts.borderize_drag = settings.borderize_drag && auto_border_enabled;
  opts.borderize_drag_threshold = settings.borderize_drag_threshold;
  if (opts.borderize_drag) {
    const auto *client =
        ctx.client_data ? ctx.client_data : session->getClientData();
    const bool selection_has_ground =
        SelectionActions::selectionHasGround(*map, selection, client);
    opts.on_borderize_tiles = SelectionActions::makeBorderizeCallback(
        *map, *bs, &session->getHistoryManager(), &affected_tiles,
        selection_has_ground);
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

void MapBrushFeedbackCoordinator::cancelActiveDrag(
    Brushes::BrushController *brush_controller,
    Core::ISessionUiState *ui_state) {
  if (is_brush_dragging_) {
    is_brush_dragging_ = false;
    if (brush_controller) {
      brush_controller->cancelStroke();
    }
  }
  if (is_dragging_) {
    is_dragging_ = false;
    if (ui_state) {
      ui_state->getPreviewService().clearPreview();
    }
  }
}

void MapBrushFeedbackCoordinator::updateBucketPreview(
    const Context &ctx, const Domain::ICoordinateTransformer &camera,
    const Domain::Position &pos, bool ignore_room_walls, bool erase_mode,
    Core::IEditorSessionView *session, int64_t anim_item_ms,
    int64_t anim_creature_ms, std::optional<glm::vec2> pixel_offset,
    HoveredItemPicker hovered_item_picker) {
  if (!session || !session->getMap() || !bucket_preview_cache_ ||
      !ctx.brush_controller || !ctx.brush_controller->isBucketMode() ||
      !ctx.brush_controller->getCurrentBrush() ||
      !ctx.brush_controller->canUseBucketForCurrentBrush()) {
    clearBucketPreview(ctx.brush_controller);
    return;
  }

  Brushes::BrushSystem *bs =
      ctx.brush_system ? ctx.brush_system : session->getBrushSystem();
  const Brushes::BrushRegistry *reg =
      bs ? &bs->getRegistry() : ctx.brush_controller->getBrushRegistry();
  if (!reg) {
    clearBucketPreview(ctx.brush_controller);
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
  req.brush_settings = ctx.brush_controller->getBrushSettingsService();
  req.client_data =
      ctx.client_data ? ctx.client_data : session->getClientData();
  req.sprite_manager = ctx.sprite_manager;
  req.view_settings =
      ctx.view_settings ? ctx.view_settings : session->getViewSettings();
  req.brush = ctx.brush_controller->getCurrentBrush();
  req.cursor_pos = pos;
  req.viewport_bounds = MagicWandSelector::computeViewportBounds(camera, pos.z);
  req.active_floor = pos.z;
  req.zoom = camera.getZoom();
  req.anim_item_ms = (anim_item_ms != 0) ? anim_item_ms : ctx.last_item_anim_ms;
  req.anim_creature_ms =
      (anim_creature_ms != 0) ? anim_creature_ms : ctx.last_creature_anim_ms;
  req.ignore_room_walls = ignore_room_walls;
  req.erase_mode = erase_mode;

  uint16_t hovered_border_id = 0;
  const bool use_pixel_perfect =
      ctx.selection_settings && ctx.selection_settings->use_pixel_perfect;
  if (pixel_offset.has_value() && sel_mask.empty() && use_pixel_perfect &&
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
      const uint16_t picked = hovered_item_picker(
          pos, *pixel_offset, session, req.zoom, req.anim_item_ms);
      if (picked != 0 && reg->isRegisteredBorderItem(picked)) {
        hovered_border_id = picked;
      }
    }
  }
  req.hovered_item_id = hovered_border_id;
  req.selection_revision = sel_rev;
  req.selection_mask = sel_mask;

  BucketRegionPreview::update(req, *bucket_preview_cache_);
  const auto &pv = bucket_preview_cache_->preview;
  if (!pv.badge_text.empty()) {
    ctx.brush_controller->setBucketCursorHint(Core::CanvasCursorSpec{
        .kind = pv.outside_selection_mask ? Core::CanvasCursorKind::NotAllowed
                                          : Core::CanvasCursorKind::Bucket,
        .badgeText = pv.badge_text,
        .badgeAccentArgb = pv.badge_accent_argb});
  } else {
    ctx.brush_controller->clearBucketCursorHint();
  }
}

void MapBrushFeedbackCoordinator::clearBucketPreview(
    Brushes::BrushController *brush_controller) noexcept {
  bucket_sel_cache_valid_ = false;
  bucket_sel_cache_positions_.clear();
  if (bucket_preview_cache_) {
    bucket_preview_cache_->clear();
  }
  if (brush_controller) {
    brush_controller->clearBucketCursorHint();
  }
}

const BucketPreviewData *
MapBrushFeedbackCoordinator::getBucketPreview() const noexcept {
  return bucket_preview_cache_ ? &bucket_preview_cache_->preview : nullptr;
}

} // namespace MapEditor::AppLogic
