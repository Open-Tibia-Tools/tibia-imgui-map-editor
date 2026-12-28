#include "Application/Selection/WysiwygPreviewSilhouetteBuilder.h"

#include "Application/Selection/MagicWandPreviewContour.h"
#include "Application/Selection/SilhouetteTargetUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewTileOverrideProvider.h"
#include "Services/TechnicalItemRegistry.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <span>

namespace MapEditor::AppLogic {

namespace {

using Domain::Selection::EntityId;
using Domain::Selection::EntityType;
using Services::Preview::OverrideTileRoles;
using Services::Preview::PreviewItemRole;
using Services::Preview::PreviewTileOverrideProvider;

enum class PassKind : uint8_t {
  Primary = 0,
  Alert = 1,
};

struct PassClassifyContext {
  const PreviewTileOverrideProvider *preview_overrides = nullptr;
  PassKind pass = PassKind::Primary;
};

[[nodiscard]] PreviewItemRole
resolveEntityRole(const OverrideTileRoles &roles, const EntityId &id) noexcept {
  switch (id.type) {
  case EntityType::Ground: return roles.ground_role;
  case EntityType::Creature: return roles.creature_role;
  case EntityType::Item:
    return (id.stack_index < roles.item_roles.size())
               ? roles.item_roles[id.stack_index]
               : PreviewItemRole::ContextExisting;
  case EntityType::Spawn: break;
  }
  return PreviewItemRole::ContextExisting;
}

[[nodiscard]] SilhouetteMaskRole
classifyPassEntity(const OverrideTileRoles &roles, const EntityId &id,
                   PassKind pass) noexcept {
  const PreviewItemRole role = resolveEntityRole(roles, id);
  switch (pass) {
  case PassKind::Primary:
    if (roles.is_invalid) return SilhouetteMaskRole::Occluder;
    return (role == PreviewItemRole::Primary ||
            role == PreviewItemRole::AutoBorderDelta)
               ? SilhouetteMaskRole::Target
               : SilhouetteMaskRole::Occluder;
  case PassKind::Alert:
    if (role == PreviewItemRole::Doomed ||
        (roles.is_invalid && (role == PreviewItemRole::Primary ||
                              role == PreviewItemRole::AutoBorderDelta))) {
      return SilhouetteMaskRole::Target;
    }
    return SilhouetteMaskRole::Occluder;
  }
  return SilhouetteMaskRole::Occluder;
}

[[nodiscard]] SilhouetteMaskRole
classifyWysiwygEntity(const EntityId &id, const Domain::ItemType *,
                      const Domain::Item *, const void *raw_user) {
  const auto *ctx = static_cast<const PassClassifyContext *>(raw_user);
  if (!ctx || !ctx->preview_overrides) return SilhouetteMaskRole::Occluder;
  const OverrideTileRoles *roles =
      ctx->preview_overrides->findTileRoles(id.position);
  if (!roles) return SilhouetteMaskRole::Occluder;
  return classifyPassEntity(*roles, id, ctx->pass);
}

[[nodiscard]] uint8_t classifyWysiwygGroup(const EntityId &id,
                                           const Domain::ItemType *type,
                                           const Domain::Item *,
                                           const void *raw_user) noexcept {
  const auto *ctx = static_cast<const PassClassifyContext *>(raw_user);
  const OverrideTileRoles *roles =
      (ctx && ctx->preview_overrides)
          ? ctx->preview_overrides->findTileRoles(id.position)
          : nullptr;
  if ((roles && roles->use_closed_outer_silhouette) ||
      id.type == EntityType::Ground) {
    return 1u;
  }
  if (id.type == EntityType::Item && type != nullptr &&
      (type->isBorder() || type->isRegisteredBorder())) {
    return 2u;
  }
  return 3u;
}

[[nodiscard]] const Rendering::SpriteAlphaMaskCache *
resolveAlphaCache(const WysiwygPreviewSilhouetteRequest &req) noexcept {
  return req.sprite_manager ? &req.sprite_manager->getAlphaMaskCache() : nullptr;
}

void predecodeTileTargets(
    TilePartCollector &collector, const Domain::Tile &tile,
    const Domain::Position &pos, const OverrideTileRoles &roles,
    Services::SpriteManager *sprite_manager,
    const Rendering::SpriteAlphaMaskCache *alpha_cache,
    std::vector<uint32_t> &predecode_ids, bool &out_exceeded_cap,
    bool &out_decoded_any) {
  if (!alpha_cache) {
    return;
  }
  collector.visitTileClassified(
      tile, pos, 0.0f, 0.0f, /*fallback_frame0=*/false,
      [&roles](const EntityId &id, const Domain::ItemType *,
               const Domain::Item *) {
        if (classifyPassEntity(roles, id, PassKind::Primary) ==
                SilhouetteMaskRole::Target ||
            classifyPassEntity(roles, id, PassKind::Alert) ==
                SilhouetteMaskRole::Target) {
          return SilhouetteMaskRole::Target;
        }
        return SilhouetteMaskRole::Ignore;
      },
      [](const EntityId &, SilhouetteMaskRole role, const Domain::ItemType *,
         float, float, float, const Rendering::SpriteDimensionsResolver &) {
        return role == SilhouetteMaskRole::Target;
      },
      [&](const EntityId &, SilhouetteMaskRole, const Domain::ItemType *,
          const Domain::Item *,
          const std::vector<Rendering::SpritePartRect> &parts) {
        predecodeSpriteParts(
            parts, sprite_manager, alpha_cache, predecode_ids,
            WysiwygPreviewSilhouetteBuilder::kMaxSyncPredecodeSprites,
            &out_exceeded_cap, &out_decoded_any);
      });
}

struct TileClassificationSummary {
  Domain::Position base_origin{};
  int16_t max_override_z = Config::Map::MIN_FLOOR;
  bool has_visible_override = false;
  bool has_doomed = false;
  bool has_erase_aftermath = false;
  bool has_invalid = false;
  bool has_closed_primary = false;
  bool has_closed_alert = false;
  bool has_animated_targets = false;
  bool predecode_exceeded_cap = false;
  bool predecode_decoded_any = false;
};

void classifyOverrideTiles(
    const WysiwygPreviewSilhouetteRequest &req,
    const SelectionPickContext &pick_ctx, int16_t front_z, int16_t vis_back_z,
    bool show_creatures, bool animate_items, bool animate_creatures,
    float safe_zoom, std::vector<Domain::Position> &primary_seeds,
    std::vector<Domain::Position> &alert_seeds,
    std::vector<Domain::Position> &primary_synthetic,
    std::vector<Domain::Position> &alert_synthetic,
    std::vector<uint32_t> &predecode_ids, TileClassificationSummary &summary) {
  primary_seeds.clear();
  alert_seeds.clear();
  primary_synthetic.clear();
  alert_synthetic.clear();
  predecode_ids.clear();
  summary = {};

  const auto *overrides = req.preview_overrides;
  const auto *alpha_cache = resolveAlphaCache(req);
  const auto dims = TilePartCollector::makeDimsResolver(
      req.client_data, req.sprite_manager, nullptr);
  TilePartCollector collector(req.client_data, alpha_cache, pick_ctx, dims,
                              show_creatures);
  const bool zoom_allows_anim =
      safe_zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;

  for (const Domain::Position &pos : overrides->getOverridePositions()) {
    if (pos.z < front_z || pos.z > vis_back_z) {
      continue;
    }
    const OverrideTileRoles *roles = overrides->findTileRoles(pos);
    if (!roles) {
      continue;
    }
    if (!summary.has_visible_override) {
      summary.base_origin = pos;
      summary.max_override_z = pos.z;
      summary.has_visible_override = true;
    } else {
      summary.max_override_z = std::max(summary.max_override_z, pos.z);
    }

    if (!roles->is_invalid &&
        (roles->has_primary_target || roles->has_autoborder_target)) {
      primary_seeds.push_back(pos);
    }

    const Domain::Tile *tile = overrides->findOverrideTile(pos.x, pos.y, pos.z);
    bool tile_has_doomed = false;
    bool tile_primary_synth = false;
    bool tile_alert_synth = false;

    auto inspectTargetEntity = [&](const EntityId &id, const Domain::Item *item,
                                   const Domain::ItemType *type,
                                   PreviewItemRole role) {
      tile_has_doomed |= (role == PreviewItemRole::Doomed);
      const bool is_p = classifyPassEntity(*roles, id, PassKind::Primary) ==
                        SilhouetteMaskRole::Target;
      const bool is_a = classifyPassEntity(*roles, id, PassKind::Alert) ==
                        SilhouetteMaskRole::Target;
      if (!is_p && !is_a) return;
      if (item && isItemSyntheticIndicator(item, type, req.client_data,
                                           req.technical_items)) {
        tile_primary_synth |= is_p;
        tile_alert_synth |= is_a;
      }
      if (!summary.has_animated_targets && animate_items && zoom_allows_anim &&
          type && type->frames > 1) {
        summary.has_animated_targets = true;
      }
    };

    if (tile && !roles->is_deleted) {
      if (tile->hasGround()) {
        const Domain::Item *g = tile->getGround();
        const Domain::ItemType *gt =
            TilePartCollector::lookupItemType(g, req.client_data);
        inspectTargetEntity(EntityId{pos, EntityType::Ground, 0u}, g, gt,
                            roles->ground_role);
      }
      const auto &items = tile->getItems();
      const size_t count = std::min(items.size(), roles->item_roles.size());
      for (size_t i = 0; i < count; ++i) {
        const Domain::Item *it = items[i].get();
        const Domain::ItemType *itt =
            TilePartCollector::lookupItemType(it, req.client_data);
        inspectTargetEntity(
            EntityId{pos, EntityType::Item, static_cast<uint32_t>(i)}, it, itt,
            roles->item_roles[i]);
      }
      if (show_creatures && tile->hasCreature()) {
        const EntityId cid{pos, EntityType::Creature, 0u};
        const PreviewItemRole cr = roles->creature_role;
        tile_has_doomed |= (cr == PreviewItemRole::Doomed);
        const bool is_p = classifyPassEntity(*roles, cid, PassKind::Primary) ==
                          SilhouetteMaskRole::Target;
        const bool is_a = classifyPassEntity(*roles, cid, PassKind::Alert) ==
                          SilhouetteMaskRole::Target;
        if (is_p || is_a) {
          const Domain::Creature *creature = tile->getCreature();
          if (req.client_data &&
              !Domain::hasAppearance(req.client_data->resolveCreatureDisplayOutfit(
                  creature->outfit, creature->name, creature->is_npc))) {
            tile_primary_synth |= is_p;
            tile_alert_synth |= is_a;
          }
          if (!summary.has_animated_targets && zoom_allows_anim &&
              isCreatureAnimatedOnTile(*tile, req.client_data, animate_items,
                                       animate_creatures, safe_zoom)) {
            summary.has_animated_targets = true;
          }
        }
      }
      if (roles->has_primary_target || roles->has_autoborder_target ||
          roles->has_alert_target) {
        predecodeTileTargets(collector, *tile, pos, *roles, req.sprite_manager,
                             alpha_cache, predecode_ids,
                             summary.predecode_exceeded_cap,
                             summary.predecode_decoded_any);
      }
    }

    if (roles->use_closed_outer_silhouette) {
      if (!roles->is_invalid &&
          (roles->has_primary_target || roles->has_autoborder_target)) {
        summary.has_closed_primary = true;
      }
      if (roles->has_alert_target && tile_has_doomed) {
        summary.has_closed_alert = true;
      }
    }

    if (tile_primary_synth) primary_synthetic.push_back(pos);

    if (roles->has_alert_target) {
      if (tile_has_doomed) {
        summary.has_doomed = true;
        alert_seeds.push_back(pos);
      }
      if (roles->is_invalid) {
        summary.has_invalid = true;
        if (!tile_has_doomed) alert_seeds.push_back(pos);
      }
      if (roles->is_deleted ||
          (roles->is_erase_preview && roles->is_primary_footprint &&
           !roles->has_primary_target && !roles->has_autoborder_target &&
           !tile_has_doomed)) {
        summary.has_erase_aftermath = true;
        tile_alert_synth = true;
      }
      if (tile_alert_synth) alert_synthetic.push_back(pos);
    }
  }
}

[[nodiscard]] WysiwygPreviewSilhouetteCache::EnvKey
makeEnvKey(const WysiwygPreviewSilhouetteRequest &req, float safe_zoom,
           bool has_animated_targets, bool had_missing_masks) noexcept {
  const auto *vs = req.view_settings;
  const bool show_all_floors = vs ? vs->show_all_floors : true;
  const Core::FloorVisibilityMode vis_mode =
      vs ? vs->floor_visibility_mode : Core::FloorVisibilityMode::ClientVisible;
  const bool show_creatures = vs ? vs->show_creatures : true;
  const bool animate_items = vs ? vs->animate_items : true;
  const bool animate_creatures = vs ? vs->animate_creatures : true;
  const auto *alpha_cache = resolveAlphaCache(req);
  const auto *eff_overrides =
      req.effective_overrides
          ? req.effective_overrides
          : static_cast<const Domain::ITileOverrideProvider *>(
                req.preview_overrides);

  WysiwygPreviewSilhouetteCache::EnvKey key{};
  key.map = req.map;
  key.preview_overrides = req.preview_overrides;
  key.effective_overrides = eff_overrides;
  key.client_data = req.client_data;
  key.preview_revision =
      req.preview_overrides ? req.preview_overrides->getRevision() : 0u;
  key.effective_overrides_revision =
      eff_overrides ? eff_overrides->getOverrideRevision() : 0u;
  key.map_mutation_epoch = req.map_mutation_epoch;
  key.sprite_cache_generation =
      req.sprite_manager ? req.sprite_manager->getCacheGeneration() : 0u;
  key.alpha_mask_count =
      (had_missing_masks && alpha_cache) ? alpha_cache->size() : 0u;
  key.active_floor = req.active_floor;
  key.show_all_floors = show_all_floors;
  key.vis_mode = vis_mode;
  key.show_creatures = show_creatures;
  key.animate_items = animate_items;
  key.animate_creatures = animate_creatures;
  key.zoom_allows_anim = safe_zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  key.lod_active = Rendering::LODPolicy::isLodActive(safe_zoom);
  key.mask_step = MagicWandPreviewContour::computeMaskStep(safe_zoom);
  key.zoom_q =
      req.extract_cpu_segments ? static_cast<int>(std::lround(safe_zoom * 100.0f))
                               : 0;
  key.extract_cpu_segments = req.extract_cpu_segments;
  key.anim_item_bucket = has_animated_targets ? (req.anim_item_ms / 100) : 0;
  key.anim_creature_bucket =
      has_animated_targets ? (req.anim_creature_ms / 100) : 0;
  return key;
}

} // namespace

void WysiwygPreviewSilhouetteCache::clear() noexcept {
  has_key = false;
  needs_progressive_predecode = false;
  key = {};
  silhouette_scratch.clear();
  primary_seeds.clear();
  alert_seeds.clear();
  primary_synthetic.clear();
  alert_synthetic.clear();
  predecode_ids.clear();
  result.reset();
}

void WysiwygPreviewSilhouetteBuilder::build(
    const WysiwygPreviewSilhouetteRequest &req,
    WysiwygPreviewSilhouetteResult &out,
    WysiwygPreviewSilhouetteCache *scratch_host) {
  out.reset();
  if (!req.map || !req.preview_overrides || !req.preview_overrides->isActive() ||
      !req.sprite_manager) {
    return;
  }

  const float safe_zoom = (req.zoom > 0.0f) ? req.zoom : 1.0f;
  const auto *vs = req.view_settings;
  const bool show_all_floors = vs ? vs->show_all_floors : true;
  const Core::FloorVisibilityMode vis_mode =
      vs ? vs->floor_visibility_mode : Core::FloorVisibilityMode::ClientVisible;
  const bool show_creatures = vs ? vs->show_creatures : true;
  const bool animate_items = vs ? vs->animate_items : true;
  const bool animate_creatures = vs ? vs->animate_creatures : true;

  const auto vis_range = Rendering::FloorIterator::calculateRangeWithToggle(
      req.active_floor, show_all_floors, vis_mode);
  const int16_t front_z = static_cast<int16_t>(vis_range.end_z);
  const int16_t vis_back_z = static_cast<int16_t>(vis_range.start_z);

  SelectionPickContext pick_ctx{};
  pick_ctx.view_settings = vs;
  pick_ctx.sprite_manager = req.sprite_manager;
  pick_ctx.current_floor = req.active_floor;
  pick_ctx.zoom = safe_zoom;
  pick_ctx.anim_time_ms = req.anim_item_ms;
  pick_ctx.anim_creature_ms = req.anim_creature_ms;
  pick_ctx.allow_lazy_decode = false;
  pick_ctx.map_mutation_epoch = req.map_mutation_epoch;
  pick_ctx.fluid_mapping = req.map->getFormatProfile().fluid_mapping;

  std::vector<Domain::Position> local_p_seeds, local_a_seeds;
  std::vector<Domain::Position> local_p_synth, local_a_synth;
  std::vector<uint32_t> local_predecode;
  UnifiedSilhouetteScratch local_scratch;

  auto &primary_seeds =
      scratch_host ? scratch_host->primary_seeds : local_p_seeds;
  auto &alert_seeds = scratch_host ? scratch_host->alert_seeds : local_a_seeds;
  auto &primary_synth =
      scratch_host ? scratch_host->primary_synthetic : local_p_synth;
  auto &alert_synth =
      scratch_host ? scratch_host->alert_synthetic : local_a_synth;
  auto &predecode_ids =
      scratch_host ? scratch_host->predecode_ids : local_predecode;
  UnifiedSilhouetteScratch *scratch =
      scratch_host ? &scratch_host->silhouette_scratch : &local_scratch;

  TileClassificationSummary summary{};
  classifyOverrideTiles(req, pick_ctx, front_z, vis_back_z, show_creatures,
                        animate_items, animate_creatures, safe_zoom,
                        primary_seeds, alert_seeds, primary_synth, alert_synth,
                        predecode_ids, summary);
  if (!summary.has_visible_override) {
    return;
  }

  const int16_t back_z = std::min(vis_back_z, summary.max_override_z);
  const int search_range = TilePartCollector::computeSearchRange(
      req.client_data, req.sprite_manager, 8,
      scratch_host ? &scratch_host->search_range_cache : nullptr);
  const Domain::ITileOverrideProvider *eff_overrides =
      req.effective_overrides
          ? req.effective_overrides
          : static_cast<const Domain::ITileOverrideProvider *>(
                req.preview_overrides);

  auto runPass = [&](PassKind pass, std::span<const Domain::Position> seeds,
                     std::span<const Domain::Position> synthetic,
                     bool close_holes,
                     UnifiedSilhouetteResult &dst) -> bool {
    if (seeds.empty() && synthetic.empty()) {
      return false;
    }
    PassClassifyContext ctx{req.preview_overrides, pass};
    UnifiedSilhouetteInput in{};
    in.map = req.map;
    in.tile_override = eff_overrides;
    in.client_data = req.client_data;
    in.pick_ctx = &pick_ctx;
    in.base_origin =
        Domain::Position{summary.base_origin.x, summary.base_origin.y, back_z};
    in.active_floor = req.active_floor;
    in.front_z = front_z;
    in.back_z = back_z;
    in.search_range = search_range;
    in.extract_cpu_segments = req.extract_cpu_segments;
    in.build_hatch = false;
    in.max_mask_dim_override = kMaxMaskDim;
    in.max_mask_pixels_override = kMaxMaskPixels;
    in.seed_tiles = seeds;
    in.synthetic_solid_tiles = synthetic;
    in.classify_fn = &classifyWysiwygEntity;
    in.classify_group_fn = &classifyWysiwygGroup;
    in.cutout_same_diag_ne_occluders = true;
    in.close_target_holes_radius_px =
        close_holes ? kCarpetHoleCloseRadiusPx : 0;
    in.user_data = &ctx;

    const bool ok = UnifiedSilhouetteMask::build(in, dst, scratch);
    out.had_missing_masks |= dst.had_missing_masks;
    return ok && dst.mask.isValid();
  };

  // Pass 1: Unified Primary Gold (footprint Primary + AutoBorderDelta)
  if (req.preview_overrides->hasAnyPrimary() ||
      req.preview_overrides->hasAnyAutoborder()) {
    out.has_primary = runPass(PassKind::Primary, primary_seeds, primary_synth,
                              summary.has_closed_primary, out.primary);
  }

  // Pass 2: Alert Red (DoomedEntities > LiveEraseAftermath > InvalidPlacement)
  if (req.preview_overrides->hasAnyAlert()) {
    const PreviewAlertKind kind =
        summary.has_doomed
            ? PreviewAlertKind::DoomedEntities
            : (summary.has_erase_aftermath
                   ? PreviewAlertKind::LiveEraseAftermath
                   : (summary.has_invalid ? PreviewAlertKind::InvalidPlacement
                                          : PreviewAlertKind::None));
    if (kind != PreviewAlertKind::None) {
      if (runPass(PassKind::Alert, alert_seeds, alert_synth,
                  summary.has_closed_alert, out.alert)) {
        out.has_alert = true;
        out.alert_kind = kind;
      }
    }
  }

  out.had_missing_masks |= summary.predecode_exceeded_cap;
  out.has_animated_targets = summary.has_animated_targets;
  out.active = out.has_primary || out.has_alert;
  if (scratch_host) {
    scratch_host->needs_progressive_predecode =
        summary.predecode_exceeded_cap && summary.predecode_decoded_any;
  }
}

const WysiwygPreviewSilhouetteResult &
WysiwygPreviewSilhouetteBuilder::updateCached(
    const WysiwygPreviewSilhouetteRequest &req,
    WysiwygPreviewSilhouetteCache &cache) {
  if (!req.map || !req.preview_overrides || !req.preview_overrides->isActive() ||
      !req.sprite_manager) {
    if (cache.has_key || cache.result.active) {
      cache.clear();
    }
    return cache.result;
  }

  const float safe_zoom = (req.zoom > 0.0f) ? req.zoom : 1.0f;
  const auto lookup_key =
      makeEnvKey(req, safe_zoom, cache.result.has_animated_targets,
                 cache.result.had_missing_masks);
  if (cache.has_key && !cache.needs_progressive_predecode &&
      cache.key == lookup_key) {
    return cache.result;
  }

  build(req, cache.result, &cache);
  if (cache.result.has_primary && cache.result.primary.mask.isValid())
    cache.result.primary.mask.revision = cache.next_revision++;
  if (cache.result.has_alert && cache.result.alert.mask.isValid())
    cache.result.alert.mask.revision = cache.next_revision++;

  cache.has_key = true;
  cache.key = makeEnvKey(req, safe_zoom, cache.result.has_animated_targets,
                         cache.result.had_missing_masks);
  return cache.result;
}

} // namespace MapEditor::AppLogic
