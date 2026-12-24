#include "MapInputController.h"
#include "Application/EditorSession.h"
#include "Application/Selection/BucketRegionPreview.h"
#include "Application/Selection/FloorScopeHelper.h"
#include "Application/Selection/MagicWandSelector.h"
#include "Application/Selection/PixelPerfectSelectionStrategy.h"
#include "Application/Selection/SmartSelectionStrategy.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushSystem.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <cmath>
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
  return !entry.isValid() || (mods & (GLFW_MOD_CONTROL | GLFW_MOD_SHIFT)) != 0;
}

} // namespace

MapInputController::MapInputController(Domain::SelectionSettings &settings,
                                       Services::ClientDataService *client_data)
    : settings_(settings), client_data_(client_data),
      magic_wand_preview_cache_(std::make_unique<MagicWandPreviewCache>()),
      bucket_preview_cache_(std::make_unique<BucketRegionPreviewCache>()) {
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

  const bool effective_border_is_ground =
      settings_.border_is_ground && !settings_.use_pixel_perfect;
  applySingleEntrySelection(selection, map, entry,
                            (mods & GLFW_MOD_CONTROL) != 0,
                            effective_border_is_ground, client);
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

void MapInputController::onRightClick(const Domain::Position &pos, int mods,
                                      const glm::vec2 &pixel_offset,
                                      EditorSession *session, float zoom,
                                      int64_t anim_time_ms) {
  if (!session) return;
  if (brush_controller_ && brush_controller_->cancelTownTempleMode()) {
    return;
  }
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

  // Keep active brush/bucket when opening context menu over an active selection.
  const bool preserve_brush =
      brush_controller_ && brush_controller_->hasBrush() &&
      !selection.isEmpty() &&
      (brush_controller_->isBucketModeActive() ||
       selection.hasSelectionAt(target_pos));
  if (brush_controller_ && brush_controller_->hasBrush() && !preserve_brush) {
    brush_controller_->clearBrush();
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
  const bool effective_border_is_ground =
      settings_.border_is_ground && !settings_.use_pixel_perfect;
  applySingleEntrySelection(session->getSelectionService(), map, entry, false,
                            effective_border_is_ground, client);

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
  pick_ctx.extract_cpu_segments = !gpu_silhouette_enabled_;
  const auto mode = (settings_.magic_wand_mode == static_cast<int>(Domain::MagicWandMode::Neighbour))
                        ? Domain::MagicWandMode::Neighbour : Domain::MagicWandMode::Viewport;
  const auto vp_bounds = MagicWandSelector::computeViewportBounds(camera, pos.z);
  Brushes::BrushSystem *bs = brush_system_ ? brush_system_ : session->getBrushSystem();
  const Brushes::BrushRegistry *reg = bs ? &bs->getRegistry() : nullptr;
  const Services::ClientDataService *cd = client_data_ ? client_data_ : session->getClientData();
  const auto *vs = pick_ctx.view_settings;

  WandCallCacheKey key{};
  key.valid = true;
  key.session = session;
  key.map = session->getMap();
  key.client_data = cd;
  key.map_epoch = pick_ctx.map_mutation_epoch;
  key.sprite_gen = sprite_manager_ ? sprite_manager_->getCacheGeneration() : 0u;
  key.mask_count = sprite_manager_ ? sprite_manager_->getAlphaMaskCache().size() : 0u;
  key.pos = pos;
  key.px = static_cast<int>(std::floor(pixel_offset.x));
  key.py = static_cast<int>(std::floor(pixel_offset.y));
  key.zoom_q = static_cast<int>(std::lround(camera.getZoom() * 100.0f));
  key.anim_bucket = anim_time_ms / 100;
  key.pixel_perfect = settings_.use_pixel_perfect;
  key.hatch = settings_.hover_highlight_hatch;
  key.show_all_floors = vs ? vs->show_all_floors : true;
  key.show_creatures = vs ? vs->show_creatures : true;
  key.show_spawns = vs ? vs->show_spawns : true;
  key.vis_mode = static_cast<int>(vs ? vs->floor_visibility_mode : Core::FloorVisibilityMode::ClientVisible);
  key.animate_items = vs ? vs->animate_items : true;
  key.animate_creatures = vs ? vs->animate_creatures : true;
  key.registry = reg;
  key.registry_epoch = reg ? reg->getMutationEpoch() : 0u;
  key.mode = static_cast<int>(mode);
  key.floor_scope = static_cast<int>(settings_.floor_scope);
  key.compensated = settings_.compensated;
  key.constrain_to_room = settings_.magic_wand_constrain_to_room;
  key.visual_similarity = settings_.magic_wand_visual_similarity;
  key.visual_similarity_threshold = settings_.magic_wand_visual_similarity_threshold;
  key.extract_cpu = pick_ctx.extract_cpu_segments;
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

void MapInputController::cancelActiveDrag(EditorSession *session) {
  if (is_brush_dragging_) { is_brush_dragging_ = false; if (brush_controller_) brush_controller_->cancelStroke(); }
  if (is_dragging_) { is_dragging_ = false; if (session) session->getPreviewService().clearPreview(); }
}
void MapInputController::resetInputState(EditorSession *session) {
  cancelActiveDrag(session);
  show_context_menu_ = false;
  hover_target_ = HoverTargetInfo::invalid();
  hover_cache_key_.valid = false;
  clearMagicWandPreview();
  clearBucketPreview();
}
void MapInputController::updateHoverTarget(const Domain::Position &pos, const glm::vec2 &pixel_offset,
                                           EditorSession *session, float zoom, int64_t anim_time_ms) {
  if (!session || !session->getMap() || !settings_.hover_highlight || hasBrush() || is_dragging_ || is_brush_dragging_) {
    clearHoverTarget();
    return;
  }
  ensureCorrectStrategy(session);
  const auto pick_ctx = buildPickContext(pos, zoom, anim_time_ms, false, session);
  const auto *vs = pick_ctx.view_settings;
  PickCacheBaseKey key{};
  key.valid = true;
  key.session = session;
  key.map = session->getMap();
  key.client_data = client_data_ ? client_data_ : session->getClientData();
  key.map_epoch = pick_ctx.map_mutation_epoch;
  key.sprite_gen = sprite_manager_ ? sprite_manager_->getCacheGeneration() : 0u;
  key.mask_count = sprite_manager_ ? sprite_manager_->getAlphaMaskCache().size() : 0u;
  key.pos = pos;
  key.px = static_cast<int>(std::floor(pixel_offset.x));
  key.py = static_cast<int>(std::floor(pixel_offset.y));
  key.zoom_q = static_cast<int>(std::lround(zoom * 100.0f));
  key.anim_bucket = anim_time_ms / 100;
  key.pixel_perfect = settings_.use_pixel_perfect;
  key.hatch = settings_.hover_highlight_hatch;
  key.show_all_floors = vs ? vs->show_all_floors : true;
  key.show_creatures = vs ? vs->show_creatures : true;
  key.show_spawns = vs ? vs->show_spawns : true;
  key.vis_mode = static_cast<int>(vs ? vs->floor_visibility_mode : Core::FloorVisibilityMode::ClientVisible);
  key.animate_items = vs ? vs->animate_items : true;
  key.animate_creatures = vs ? vs->animate_creatures : true;
  if (hover_cache_key_ == key) {
    return;
  }
  hover_target_ = current_strategy_->pickHoverTarget(session->getMap(), pos, pixel_offset, pick_ctx);
  hover_cache_key_ = key;
}
uint16_t MapInputController::pickPixelPerfectHoveredItemId(
    const Domain::Position &pos, const glm::vec2 &pixel_offset,
    EditorSession *session, float zoom, int64_t anim_time_ms) {
  if (!settings_.use_pixel_perfect || !session || !session->getMap()) {
    return 0;
  }
  ensureCorrectStrategy(session);
  const SelectionEntry entry = current_strategy_->selectAt(
      session->getMap(), pos, pixel_offset,
      buildPickContext(pos, zoom, anim_time_ms, false, session));
  if (!entry.isValid() || entry.getType() != EntityType::Item ||
      entry.getPosition() != pos) {
    return 0;
  }
  return entry.item_id;
}
bool MapInputController::hasBrush() const { return brush_controller_ && brush_controller_->hasBrush(); }
bool MapInputController::toggleSelectionTool() { return brush_controller_ && brush_controller_->toggleSelectionTool(); }

} // namespace MapEditor::AppLogic
