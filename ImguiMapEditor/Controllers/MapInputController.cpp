#include "MapInputController.h"
#include "Rendering/Selection/MagicWandSelector.h"
#include "Rendering/Selection/PixelPerfectSelectionStrategy.h"
#include "Rendering/Selection/SmartSelectionStrategy.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushSystem.h"
#include "Core/ICanvasModeService.h"
#include "Core/IEditorSessionView.h"
#include "Core/KeyCodes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "Services/Selection/FloorScopeHelper.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include <cmath>
#include <spdlog/spdlog.h>

namespace MapEditor::Controllers {

using namespace Domain::Selection;
using Core::IMapBrushFeedbackCoordinator;
using Rendering::MagicWandPreviewCache;
using Rendering::MagicWandSelector;
using Rendering::PixelPerfectSelectionStrategy;
using Rendering::SelectionPickContext;
using Rendering::SmartSelectionStrategy;
using Services::Selection::BucketPreviewData;
using Services::Selection::HoverTargetInfo;
using Services::Selection::MagicWandPreview;
using Services::Selection::SelectionOperationMode;
using Services::Selection::findSelectedLowerFloorTile;
using Services::Selection::hasSelectionInTileStack;
using Services::Selection::selectBoxRegion;
using Services::Selection::selectTileStackAcrossFloors;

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

bool isBorderLayerEntry(const Domain::ChunkedMap *map,
                        const SelectionEntry &entry,
                        const Services::ClientDataService *client_data) {
  if (!map || !entry.isValid() || entry.getType() != EntityType::Item) {
    return false;
  }
  const Domain::Tile *tile = map->getTile(entry.getPosition());
  const Domain::Item *item = tile ? tile->getItem(entry.getStackIndex()) : nullptr;
  return Services::Selection::SelectionService::isBorderLayerItem(item, client_data);
}
void applySingleEntrySelection(Services::Selection::SelectionService &selection,
                               Domain::ChunkedMap *map,
                               const SelectionEntry &entry, bool toggle,
                               bool border_is_ground,
                               const Services::ClientDataService *client_data) {
  const bool group_border = border_is_ground && isBorderLayerEntry(map, entry, client_data);
  if (toggle) {
    if (group_border) selection.toggleGroundAndBorders(map, entry.getPosition(), client_data);
    else selection.toggleEntity(map, entry);
    return;
  }
  if (group_border) {
    selection.selectGroundAndBorders(map, entry.getPosition(), true, client_data);
    return;
  }
  Services::Selection::SelectionService::BatchScope batch(selection);
  selection.clear();
  selection.addEntity(entry);
}

bool shouldPreserveContextSelection(
    const Services::Selection::SelectionService &selection,
    const Domain::Position &target_pos, const SelectionEntry &entry, int mods) {
  if (entry.isValid() && selection.isSelected(entry.id)) return true;
  if (!selection.hasSelectionAt(target_pos)) return false;
  return !entry.isValid() ||
         Core::hasAnyMod(Core::modFromMask(static_cast<uint32_t>(mods)),
                         Core::KeyMod::Control | Core::KeyMod::Shift);
}

} // namespace

MapInputController::MapInputController(
    Domain::SelectionSettings &settings,
    const Services::ClientDataService *client_data,
    std::unique_ptr<Core::IMapBrushFeedbackCoordinator> brush_feedback)
    : settings_(settings), client_data_(client_data),
      magic_wand_preview_cache_(std::make_unique<MagicWandPreviewCache>()),
      brush_feedback_(std::move(brush_feedback)) {
  ensureCorrectStrategy();
}

MapInputController::~MapInputController() = default;

void MapInputController::ensureCorrectStrategy(
    const Core::IMapDocumentView *document) {
  const auto *effective_client =
      client_data_ ? client_data_ : (document ? document->getClientData() : nullptr);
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

void MapInputController::setClientDataService(const Services::ClientDataService *client_data) {
  client_data_ = client_data;
  current_strategy_.reset();
  clearMagicWandPreview();
  clearBucketPreview();
  ensureCorrectStrategy();
}
void MapInputController::setSpriteManager(Services::SpriteManager *sprite_manager) noexcept {
  sprite_manager_ = sprite_manager;
  clearMagicWandPreview();
  clearBucketPreview();
}
SelectionPickContext MapInputController::buildPickContext(
    const Domain::Position &pos, float zoom, int64_t anim_time_ms,
    bool allow_lazy_decode, const Core::IMapDocumentView *document) const {
  SelectionPickContext ctx{};
  ctx.view_settings = view_settings_;
  ctx.selection_settings = &settings_;
  ctx.sprite_manager = sprite_manager_;
  ctx.current_floor = pos.z;
  ctx.zoom = (zoom > 0.0f) ? zoom : (view_settings_ ? view_settings_->zoom : 1.0f);
  ctx.anim_time_ms = (anim_time_ms != 0) ? anim_time_ms : last_item_anim_ms_;
  ctx.anim_creature_ms = (anim_time_ms != 0) ? anim_time_ms : last_creature_anim_ms_;
  ctx.allow_lazy_decode = allow_lazy_decode;
  ctx.map_mutation_epoch = document ? document->getMapMutationEpoch() : 0;
  if (document && document->getMap()) {
    ctx.fluid_mapping = document->getMap()->getFormatProfile().fluid_mapping;
  }
  return ctx;
}

IMapBrushFeedbackCoordinator::Context
MapInputController::buildBrushFeedbackContext() const noexcept {
  return IMapBrushFeedbackCoordinator::Context{
      .selection_settings = &settings_,
      .client_data = client_data_,
      .sprite_manager = sprite_manager_,
      .view_settings = view_settings_,
      .brush_system = brush_system_,
      .brush_controller = brush_controller_,
      .last_item_anim_ms = last_item_anim_ms_,
      .last_creature_anim_ms = last_creature_anim_ms_,
  };
}

bool MapInputController::handleTeleportPickClick(const Domain::Position &pos) {
  if (!isTeleportPicking() || !teleport_pick_hooks_.on_pick) {
    return false;
  }
  return teleport_pick_hooks_.on_pick(pos);
}

void MapInputController::cancelTeleportPicking() {
  if (teleport_pick_hooks_.on_cancel) {
    teleport_pick_hooks_.on_cancel();
  }
}

void MapInputController::onLeftClick(const Domain::Position &pos, int mods,
                                     const glm::vec2 &pixel_offset,
                                     Core::IEditorSessionView *session,
                                     float zoom, int64_t anim_time_ms) {
  if (isTeleportPicking()) {
    (void)handleTeleportPickClick(pos);
    return;
  }
  if (!session) return;

  auto *map = session->getMap();
  auto &selection = session->getSelectionService();
  const auto *client = client_data_ ? client_data_ : session->getClientData();
  const auto *view = view_settings_ ? view_settings_ : session->getViewSettings();

  // Ctrl+Alt+Click: smart pick brush using active strategy (PP-9).
  if (Core::hasMod(mods, Core::KeyMod::Control) &&
      Core::hasMod(mods, Core::KeyMod::Alt) && brush_controller_ &&
      map) {
    ensureCorrectStrategy(session);
    const auto entry = current_strategy_->selectAt(
        map, pos, pixel_offset, buildPickContext(pos, zoom, anim_time_ms, true, session));
    const Domain::Position target = entry.isValid() ? entry.getPosition() : pos;
    const Domain::Item *preferred = resolveMutableItem(map, entry);
    if (const auto *tile = map->getTile(target); tile && mode_coordinator_) {
      if (mode_coordinator_->selectBrushFromTile(
              *tile, Brushes::BrushPickMode::Smart, preferred,
              Core::BrushActivationReason::Eyedropper)) {
        return;
      }
    }
  }

  // Brush mode: never fall through to selection if click is rejected.
  if (brush_controller_ && brush_controller_->hasBrush()) {
    if (brush_feedback_) {
      brush_feedback_->applySingleBrushClick(buildBrushFeedbackContext(), pos,
                                             mods, session);
    }
    return;
  }

  if (!map) return;

  const bool show_all = view ? view->show_all_floors : true;
  const auto vis_mode = view ? view->floor_visibility_mode
                             : Core::FloorVisibilityMode::ClientVisible;
  if (Core::hasMod(mods, Core::KeyMod::Control) &&
      Core::hasMod(mods, Core::KeyMod::Shift)) {
    const bool selected = hasSelectionInTileStack(
        map, selection, pos, settings_.floor_scope, settings_.compensated,
        show_all, client, vis_mode);
    selectTileStackAcrossFloors(map, selection, pos, settings_.floor_scope,
        selected ? SelectionOperationMode::Subtract : SelectionOperationMode::Add,
        settings_.compensated, show_all, view, client, vis_mode);
    return;
  }
  if (Core::hasMod(mods, Core::KeyMod::Shift)) {
    selectTileStackAcrossFloors(map, selection, pos, settings_.floor_scope,
        SelectionOperationMode::Replace, settings_.compensated, show_all, view, client, vis_mode);
    return;
  }
  ensureCorrectStrategy(session);
  const auto entry = current_strategy_->selectAt(
      map, pos, pixel_offset, buildPickContext(pos, zoom, anim_time_ms, true, session));
  if (!entry.isValid()) {
    if (!Core::hasMod(mods, Core::KeyMod::Control)) {
      if (findSelectedLowerFloorTile(selection, pos, view).has_value()) return;
      selection.clear();
    }
    return;
  }

  const bool effective_border_is_ground =
      settings_.border_is_ground && !settings_.use_pixel_perfect;
  applySingleEntrySelection(selection, map, entry,
                            Core::hasMod(mods, Core::KeyMod::Control),
                            effective_border_is_ground, client);
}

bool MapInputController::isSomethingSelectedAt(
    const Domain::Position &pos, const glm::vec2 &pixel_offset,
    Core::IEditorSessionView *session, float zoom, int64_t anim_time_ms) {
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

void MapInputController::onRightClick(const Domain::Position &pos, int mods,
                                      const glm::vec2 &pixel_offset,
                                      Core::IEditorSessionView *session,
                                      float zoom, int64_t anim_time_ms) {
  if (isTeleportPicking()) {
    cancelTeleportPicking();
    show_context_menu_ = false;
    return;
  }
  if (!session) return;
  auto *map = session->getMap();
  auto &selection = session->getSelectionService();
  const auto *client = client_data_ ? client_data_ : session->getClientData();

  Domain::Position target_pos = pos;
  SelectionEntry entry = SelectionEntry::invalid();
  if (map) {
    ensureCorrectStrategy(session);
    entry = current_strategy_->selectAt(
        map, pos, pixel_offset, buildPickContext(pos, zoom, anim_time_ms, true, session));
    if (entry.isValid()) target_pos = entry.getPosition();
    else if (auto lower = findSelectedLowerFloorTile(
                 selection, pos,
                 view_settings_ ? view_settings_ : session->getViewSettings())) {
      target_pos = *lower;
    }
  }

  bool preserve_brush = false;
  if (mode_coordinator_) {
    const auto transition = mode_coordinator_->handleCanvasRightClick(
        !selection.isEmpty(), selection.hasSelectionAt(target_pos));
    if (transition == Core::RightClickTransition::CancelledOverride) {
      return;
    }
    preserve_brush =
        (transition == Core::RightClickTransition::OpenMenuPreservingBrush);
  }

  if (map) {
    if (!preserve_brush &&
        !shouldPreserveContextSelection(selection, target_pos, entry, mods)) {
      if (!entry.isValid()) {
        selection.clear();
      } else {
        const bool effective_border_is_ground =
            settings_.border_is_ground && !settings_.use_pixel_perfect;
        applySingleEntrySelection(selection, map, entry, false,
                                  effective_border_is_ground, client);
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
                                       Core::IEditorSessionView *session,
                                       float zoom, int64_t anim_time_ms) {
  if (isTeleportPicking() || !session ||
      (brush_controller_ && brush_controller_->hasBrush())) {
    return;
  }
  if (app_settings_ && !app_settings_->doubleClickOpensProperties) {
    return;
  }
  auto *map = session->getMap();
  if (!map) {
    return;
  }

  auto &selection = session->getSelectionService();
  const auto *client = client_data_ ? client_data_ : session->getClientData();
  const auto *item_store =
      client ? &client->getItemDefinitionStore() : nullptr;
  const auto *view =
      view_settings_ ? view_settings_ : session->getViewSettings();
  const bool preserve_multi_selection = (selection.getUniqueTileCount() > 1u);

  const auto resolve_opts =
      Services::Properties::TargetResolveOptions::fromViewSettings(
          view, settings_.use_pixel_perfect, item_store);

  ensureCorrectStrategy(session);
  const auto entry = current_strategy_->selectAt(
      map, pos, pixel_offset,
      buildPickContext(pos, zoom, anim_time_ms, true, session));

  Services::Properties::PropertyTarget target{};
  if (preserve_multi_selection) {
    // Preserve multi-tile selection untouched; inspect cursor tile only.
    if (settings_.use_pixel_perfect && entry.isValid()) {
      target = Services::Properties::PropertyTargetResolver::
          resolveFromSelectionEntry(*map, entry);
    }
    if (!target.isValid()) {
      target = Services::Properties::PropertyTargetResolver::
          resolveForDoubleClick(*map, &selection, pos, resolve_opts);
    }
  } else if (entry.isValid()) {
    const bool effective_border_is_ground =
        settings_.border_is_ground && !settings_.use_pixel_perfect;
    applySingleEntrySelection(selection, map, entry, false,
                              effective_border_is_ground, client);
    target = Services::Properties::PropertyTargetResolver::resolveForTileOpen(
        *map, &selection, entry.getPosition(), resolve_opts);
  } else {
    target = Services::Properties::PropertyTargetResolver::
        resolveForDoubleClick(*map, &selection, pos, resolve_opts);
  }

  if (target.isValid() && open_property_target_callback_) {
    open_property_target_callback_(target);
  }
}

void MapInputController::applyBoxSelection(const Domain::Position &start_tile,
                                           const Domain::Position &end_tile,
                                           SelectionOperationMode mode,
                                           Core::IEditorSessionView *session) {
  if (!session || !session->getMap()) return;
  const auto *view = view_settings_ ? view_settings_ : session->getViewSettings();
  const auto *client = client_data_ ? client_data_ : session->getClientData();
  selectBoxRegion(session->getMap(), session->getSelectionService(),
                  start_tile.x, start_tile.y, end_tile.x, end_tile.y,
                  start_tile.z, &settings_, mode, view, client);
}

size_t MapInputController::onMagicWandClick(
    const Domain::ICoordinateTransformer &camera, const Domain::Position &pos,
    const glm::vec2 &pixel_offset, int mods, Core::IEditorSessionView *session,
    int64_t anim_time_ms) {
  if (!session || !session->getMap()) return 0;
  ensureCorrectStrategy(session);
  const auto pick_ctx = buildPickContext(pos, camera.getZoom(), anim_time_ms, true, session);
  const auto mode = (settings_.magic_wand_mode == static_cast<int>(Domain::MagicWandMode::Neighbour))
                        ? Domain::MagicWandMode::Neighbour : Domain::MagicWandMode::Viewport;
  Brushes::BrushSystem *bs = brush_system_ ? brush_system_ : session->getBrushSystem();
  return MagicWandSelector::select(session->getMap(), session->getSelectionService(), *current_strategy_,
      camera, pos, pixel_offset, pick_ctx, mode, Core::hasMod(mods, Core::KeyMod::Control),
      bs ? &bs->getRegistry() : nullptr, client_data_ ? client_data_ : session->getClientData(),
      settings_.magic_wand_constrain_to_room);
}
MapInputController::PickCacheBaseKey MapInputController::buildPickCacheBaseKey(
    const Domain::Position &pos, const glm::vec2 &pixel_offset, float zoom,
    int64_t anim_time_ms, const Core::IMapDocumentView *document,
    const SelectionPickContext &pick_ctx) const {
  const auto *vs = pick_ctx.view_settings;
  PickCacheBaseKey key{};
  key.valid = true;
  key.document = document;
  key.map = document->getMap();
  key.client_data = client_data_ ? client_data_ : document->getClientData();
  key.map_epoch = pick_ctx.map_mutation_epoch;
  key.sprite_gen = sprite_manager_ ? sprite_manager_->getCacheGeneration() : 0u;
  key.mask_count = sprite_manager_ ? sprite_manager_->getAlphaMaskCache().size() : 0u;
  key.pos = pos;
  key.px = static_cast<int>(std::floor(pixel_offset.x));
  key.py = static_cast<int>(std::floor(pixel_offset.y));
  key.zoom_q = static_cast<int>(std::lround(zoom * 100.0f));
  key.anim_bucket = anim_time_ms / 100;
  key.pixel_perfect = settings_.use_pixel_perfect;
  key.show_all_floors = vs ? vs->show_all_floors : true;
  key.show_creatures = vs ? vs->show_creatures : true;
  key.show_spawns = vs ? vs->show_spawns : true;
  key.vis_mode = static_cast<int>(vs ? vs->floor_visibility_mode : Core::FloorVisibilityMode::ClientVisible);
  key.animate_items = vs ? vs->animate_items : true;
  key.animate_creatures = vs ? vs->animate_creatures : true;
  return key;
}

void MapInputController::updateMagicWandPreview(
    const Domain::ICoordinateTransformer &camera, const Domain::Position &pos,
    const glm::vec2 &pixel_offset, bool additive,
    Core::IEditorSessionView *session, int64_t anim_time_ms) {
  if (!session || !session->getMap() || !magic_wand_preview_cache_) {
    clearMagicWandPreview();
    return;
  }
  ensureCorrectStrategy(session);
  const auto pick_ctx =
      buildPickContext(pos, camera.getZoom(), anim_time_ms, false, session);
  const auto mode = (settings_.magic_wand_mode == static_cast<int>(Domain::MagicWandMode::Neighbour))
                        ? Domain::MagicWandMode::Neighbour : Domain::MagicWandMode::Viewport;
  const auto vp_bounds = MagicWandSelector::computeViewportBounds(camera, pos.z);
  Brushes::BrushSystem *bs = brush_system_ ? brush_system_ : session->getBrushSystem();
  const Brushes::BrushRegistry *reg = bs ? &bs->getRegistry() : nullptr;
  const Services::ClientDataService *cd = client_data_ ? client_data_ : session->getClientData();

  WandCallCacheKey key{};
  static_cast<PickCacheBaseKey &>(key) = buildPickCacheBaseKey(
      pos, pixel_offset, camera.getZoom(), anim_time_ms, session, pick_ctx);
  key.registry = reg;
  key.registry_epoch = reg ? reg->getMutationEpoch() : 0u;
  key.mode = static_cast<int>(mode);
  key.floor_scope = static_cast<int>(settings_.floor_scope);
  key.compensated = settings_.compensated;
  key.constrain_to_room = settings_.magic_wand_constrain_to_room;
  key.visual_similarity = settings_.magic_wand_visual_similarity;
  key.visual_similarity_threshold = settings_.magic_wand_visual_similarity_threshold;
  key.vp_min_x = vp_bounds.min_x;
  key.vp_min_y = vp_bounds.min_y;
  key.vp_max_x = vp_bounds.max_x;
  key.vp_max_y = vp_bounds.max_y;

  if (wand_call_cache_key_ == key && magic_wand_preview_cache_->has_key) {
    magic_wand_preview_cache_->preview.additive = additive;
    return;
  }
  MagicWandSelector::computePreview(session->getMap(), *current_strategy_, pos, pixel_offset,
      pick_ctx, mode, vp_bounds, additive, reg, cd,
      settings_.magic_wand_constrain_to_room, *magic_wand_preview_cache_);
  wand_call_cache_key_ = key;
}

void MapInputController::onLeftDragStart(const Domain::Position &pos, int mods,
                                         Core::IMapDocumentView *document) {
  if (isTeleportPicking() || !document || !brush_feedback_) {
    return;
  }
  if (brush_feedback_->beginDrag(buildBrushFeedbackContext(), pos, mods,
                                 document) ==
      IMapBrushFeedbackCoordinator::DragStartKind::SelectionDrag) {
    clearHoverTarget();
  }
}

void MapInputController::onLeftDragEnd(const Domain::Position &pos,
                                       Core::IEditorSessionView *session,
                                       std::optional<int> release_mods) {
  if (brush_feedback_) {
    brush_feedback_->endDrag(buildBrushFeedbackContext(), pos, session,
                             release_mods);
  }
}

void MapInputController::onMouseMove(const Domain::Position &pos,
                                     Core::IMapDocumentView *document,
                                     std::optional<int> live_mods) {
  if (brush_feedback_) {
    brush_feedback_->continueBrushDrag(buildBrushFeedbackContext(), pos,
                                       document, live_mods);
  }
}

void MapInputController::clearMagicWandPreview() noexcept {
  wand_call_cache_key_.valid = false;
  if (magic_wand_preview_cache_) {
    magic_wand_preview_cache_->clear();
  }
}

const MagicWandPreview *
MapInputController::getMagicWandPreview() const noexcept {
  return magic_wand_preview_cache_ ? &magic_wand_preview_cache_->preview
                                   : nullptr;
}

void MapInputController::updateBucketPreview(
    const Domain::ICoordinateTransformer &camera, const Domain::Position &pos,
    bool ignore_room_walls, bool erase_mode, Core::IEditorSessionView *session,
    int64_t anim_item_ms, int64_t anim_creature_ms,
    std::optional<glm::vec2> pixel_offset) {
  if (!brush_feedback_) {
    return;
  }
  const IMapBrushFeedbackCoordinator::HoveredItemPicker picker{
      .context = this,
      .pick = [](void *ctx, const Domain::Position &p, const glm::vec2 &off,
                 const Core::IMapDocumentView *doc, float z, int64_t anim_ms) {
        return static_cast<MapInputController *>(ctx)
            ->pickPixelPerfectHoveredItemId(p, off, doc, z, anim_ms);
      }};
  brush_feedback_->updateBucketPreview(buildBrushFeedbackContext(), camera, pos,
                                       ignore_room_walls, erase_mode, session,
                                       anim_item_ms, anim_creature_ms,
                                       pixel_offset, picker);
}

void MapInputController::clearBucketPreview() noexcept {
  if (brush_feedback_) {
    brush_feedback_->clearBucketPreview(brush_controller_);
  }
}

const BucketPreviewData *
MapInputController::getBucketPreview() const noexcept {
  return brush_feedback_ ? brush_feedback_->getBucketPreview() : nullptr;
}

void MapInputController::cancelActiveDrag(Core::ISessionUiState *ui_state) {
  if (brush_feedback_) {
    brush_feedback_->cancelActiveDrag(brush_controller_, ui_state);
  }
}
void MapInputController::resetInputState(Core::ISessionUiState *ui_state) {
  cancelActiveDrag(ui_state);
  show_context_menu_ = false;
  hover_target_.clear();
  hover_cache_key_.valid = false;
  clearMagicWandPreview();
  clearBucketPreview();
}
void MapInputController::updateHoverTarget(const Domain::Position &pos, const glm::vec2 &pixel_offset,
                                           const Core::IMapDocumentView *document, float zoom, int64_t anim_time_ms) {
  if (!document || !document->getMap() || !settings_.hover_highlight ||
      (brush_controller_ && brush_controller_->hasBrush()) ||
      isDraggingSelection() || isBrushDragging()) {
    clearHoverTarget();
    return;
  }
  ensureCorrectStrategy(document);
  const auto pick_ctx = buildPickContext(pos, zoom, anim_time_ms, false, document);
  const PickCacheBaseKey key =
      buildPickCacheBaseKey(pos, pixel_offset, zoom, anim_time_ms, document, pick_ctx);
  if (hover_cache_key_ == key) {
    return;
  }
  hover_target_ = current_strategy_->pickHoverTarget(document->getMap(), pos, pixel_offset, pick_ctx);
  if (hover_target_.mask.isValid()) {
    hover_target_.mask.revision = ++hover_mask_revision_;
  }
  hover_cache_key_ = key;
}
uint16_t MapInputController::pickPixelPerfectHoveredItemId(
    const Domain::Position &pos, const glm::vec2 &pixel_offset,
    const Core::IMapDocumentView *document, float zoom, int64_t anim_time_ms) {
  if (!settings_.use_pixel_perfect || !document || !document->getMap()) {
    return 0;
  }
  ensureCorrectStrategy(document);
  const SelectionEntry entry = current_strategy_->selectAt(
      document->getMap(), pos, pixel_offset,
      buildPickContext(pos, zoom, anim_time_ms, false, document));
  if (!entry.isValid() || entry.getType() != EntityType::Item ||
      entry.getPosition() != pos) {
    return 0;
  }
  return entry.item_id;
}

} // namespace MapEditor::Controllers
