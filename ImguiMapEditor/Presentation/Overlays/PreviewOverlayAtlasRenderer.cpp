#include "Presentation/Overlays/PreviewOverlayAtlasRenderer.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Presentation/Overlays/PreviewRenderTraversal.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/Preview/PreviewInternalHelpers.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <utility>

namespace MapEditor::Presentation {

bool PreviewOverlayAtlasRenderer::initialize(
    Rendering::GpuDevice &device, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing *staging_ring) {
  invalidateCache();
  return atlas_batch_.initialize(device, pipelines, staging_ring);
}

void PreviewOverlayAtlasRenderer::shutdown() noexcept {
  invalidateCache();
  atlas_batch_.shutdown();
}

void PreviewOverlayAtlasRenderer::atlasBatchCallback(const ImDrawList *,
                                                     const ImDrawCmd *cmd) {
  if (!cmd) {
    return;
  }
  const auto *p =
      static_cast<const CallbackPayload *>(cmd->UserCallbackData);
  if (!p || !p->batch || !p->frame_ctx || !p->atlas_manager) {
    return;
  }
  const Core::TextureHandle atlas_tex = p->atlas_manager->getTextureHandle();
  if (!atlas_tex.isValid()) {
    return;
  }
  ImDrawData *dd = ImGui::GetDrawData();
  if (!dd || dd->DisplaySize.x <= 0.0f || dd->DisplaySize.y <= 0.0f) {
    return;
  }

  const glm::vec2 disp_pos(dd->DisplayPos.x, dd->DisplayPos.y);
  const glm::vec2 disp_size(dd->DisplaySize.x, dd->DisplaySize.y);
  const glm::vec2 fb_scale(dd->FramebufferScale.x, dd->FramebufferScale.y);
  const glm::ivec2 fb_size(
      static_cast<int>(std::lround(disp_size.x * fb_scale.x)),
      static_cast<int>(std::lround(disp_size.y * fb_scale.y)));

  const glm::ivec4 scissor(
      static_cast<int>(std::floor(std::max(p->vp_pos.x, cmd->ClipRect.x))),
      static_cast<int>(std::floor(std::max(p->vp_pos.y, cmd->ClipRect.y))),
      static_cast<int>(
          std::ceil(std::min(p->vp_pos.x + p->vp_size.x, cmd->ClipRect.z))),
      static_cast<int>(
          std::ceil(std::min(p->vp_pos.y + p->vp_size.y, cmd->ClipRect.w))));

  glm::mat4 mvp = glm::ortho(disp_pos.x, disp_pos.x + disp_size.x,
                             disp_pos.y + disp_size.y, disp_pos.y, -1.0f, 1.0f);
  mvp = glm::translate(
      mvp, glm::vec3(p->anchor_screen_px.x, p->anchor_screen_px.y, 0.0f));
  mvp = glm::scale(mvp, glm::vec3(p->zoom, p->zoom, 1.0f));
  p->batch->recordImGuiCallback(*p->frame_ctx, atlas_tex, mvp, scissor,
                                disp_pos, fb_scale, fb_size, p->first_instance,
                                p->instance_count);
}

void PreviewOverlayAtlasRenderer::emitItemToAtlas(
    const RenderContext &ctx, const EmitItemToAtlasOptions &opts,
    float &accumElev, const Rendering::SpriteDimensionsResolver &dims,
    bool &outPending, Core::TileIndicatorType &outIndicator) {
  outIndicator = Core::TileIndicatorType::None;
  if (!opts.item || opts.item->itemId == 0) {
    return;
  }
  const auto &item = *opts.item;
  const auto *itemType =
      opts.preResolvedType ? opts.preResolvedType
                           : ctx.clientData->getItemTypeByServerId(item.itemId);
  if (!itemType) {
    return;
  }
  const auto techInd = UI::Utils::resolveItemIndicator(
      itemType, ctx.clientData, ctx.technicalItems);
  if (techInd != Core::TileIndicatorType::None) {
    outIndicator = techInd;
    if (opts.recordParts && !opts.isOccluder) {
      const bool isAlert =
          opts.isInvalid ||
          item.role == Services::Preview::PreviewItemRole::Doomed;
      const bool isPrimary =
          !isAlert && isPreviewHighlightTargetRole(item.role);
      resolved_parts_.solidRects.push_back(PreviewResolvedSolidRect{
          .left = opts.tileBasePx.x,
          .top = opts.tileBasePx.y,
          .width = Config::Rendering::TILE_SIZE,
          .height = Config::Rendering::TILE_SIZE,
          .role = item.role,
          .isInvalid = opts.isInvalid,
          .isErasePreview = opts.isErasePreview,
          .isPrimaryFootprint = opts.isPrimaryFootprint,
      });
      resolved_parts_.hasAnyPrimaryTarget |= isPrimary;
      resolved_parts_.hasAnyAlertTarget |= isAlert;
    }
    return;
  }
  if (itemType->sprite_ids.empty()) {
    return;
  }

  constexpr float kTs = Config::Rendering::TILE_SIZE;
  constexpr float kMaxElev = Config::Rendering::MAX_TILE_ELEVATION;
  const float elevOffset =
      opts.applyElevation ? std::min(accumElev + item.elevationOffset, kMaxElev)
                          : 0.0f;

  computePreviewItemPartRects(
      item, *itemType, opts.worldPos, opts.tileBasePx, elevOffset, 1.0f,
      ctx.zoom, ctx.map, ctx.clientData, ctx.animTicks,
      PreviewItemPartOptions{
          .animateItems = ctx.animateItems,
          .previewHookSouth = opts.previewHookSouth,
          .previewHookEast = opts.previewHookEast,
          .replaceMapHooks = opts.replaceMapHooks,
      },
      dims, item_parts_scratch_);

  const bool isItemAnimated = (itemType->frames > 1);
  if (isItemAnimated) {
    atlas_has_animated_items_ = true;
  }

  if (opts.recordParts && !item_parts_scratch_.empty()) {
    const bool isAlert =
        !opts.isOccluder &&
        (opts.isInvalid ||
         item.role == Services::Preview::PreviewItemRole::Doomed);
    const bool isPrimary =
        !opts.isOccluder && !isAlert && isPreviewHighlightTargetRole(item.role);
    if (isItemAnimated) {
      resolved_parts_.hasAnimatedItems = true;
      if (isPrimary || isAlert) {
        resolved_parts_.hasAnimatedPrimary = true;
      }
    }
    for (const auto &part : item_parts_scratch_) {
      resolved_parts_.parts.push_back(PreviewResolvedSpritePart{
          .part = part,
          .role = opts.isOccluder
                      ? Services::Preview::PreviewItemRole::ContextExisting
                      : item.role,
          .isOccluder = opts.isOccluder,
          .isInvalid = opts.isInvalid,
          .isErasePreview = opts.isErasePreview,
          .isCreature = false,
          .isPrimaryFootprint = opts.isPrimaryFootprint,
      });
    }
    resolved_parts_.hasAnyPrimaryTarget |= isPrimary;
    resolved_parts_.hasAnyAlertTarget |= isAlert;
  }

  const float clipEps = computeCoveredCellClipEpsilonWorldPx(kTs, ctx.zoom);
  for (const auto &part : item_parts_scratch_) {
    const Rendering::AtlasRegion *reg =
        ctx.spriteManager->getSpriteRegion(part.spriteId);
    if (!reg) {
      if (ctx.spriteManager->isLoading(part.spriteId)) {
        outPending = true;
      }
      continue;
    }
    if (opts.clipToCovered) {
      forEachCoveredCellClip(
          part.left, part.top, part.width, part.height, opts.tileBasePx, kTs,
          clipEps, opts.worldPos, *ctx.occlusionScratch,
          [&](float rx0, float ry0, float rx1, float ry1, float fu0, float fv0,
              float fu1, float fv1) {
            Rendering::SpriteInstance inst{};
            inst.x = rx0;
            inst.y = ry0;
            inst.w = rx1 - rx0;
            inst.h = ry1 - ry0;
            inst.u_min = reg->u_min + (reg->u_max - reg->u_min) * fu0;
            inst.v_min = reg->v_min + (reg->v_max - reg->v_min) * fv0;
            inst.u_max = reg->u_min + (reg->u_max - reg->u_min) * fu1;
            inst.v_max = reg->v_min + (reg->v_max - reg->v_min) * fv1;
            inst.r = opts.tint.r;
            inst.g = opts.tint.g;
            inst.b = opts.tint.b;
            inst.a = opts.tint.a;
            inst.atlas_layer = static_cast<float>(reg->atlas_index);
            atlas_instances_.push_back(inst);
          });
    } else {
      Rendering::SpriteInstance inst{};
      inst.x = part.left;
      inst.y = part.top;
      inst.w = part.width;
      inst.h = part.height;
      inst.u_min = reg->u_min;
      inst.v_min = reg->v_min;
      inst.u_max = reg->u_max;
      inst.v_max = reg->v_max;
      inst.r = opts.tint.r;
      inst.g = opts.tint.g;
      inst.b = opts.tint.b;
      inst.a = opts.tint.a;
      inst.atlas_layer = static_cast<float>(reg->atlas_index);
      atlas_instances_.push_back(inst);
    }
  }

  if (opts.applyElevation && itemType->elevationPixels() > 0u) {
    accumElev = std::min(
        kMaxElev, accumElev + static_cast<float>(itemType->elevationPixels()));
  }
}

void PreviewOverlayAtlasRenderer::emitOccluderEntry(
    const RenderContext &ctx, const PreviewRenderEntry &entry,
    const glm::vec2 &tileBasePx,
    const Rendering::SpriteDimensionsResolver &dims, bool recordParts,
    bool &pending) {
  const auto &occ = ctx.occlusionScratch->occluders[entry.index];
  if (!occ.tile) {
    return;
  }

  float accumElev = 0.0f;
  forEachOccluderTileItem(
      *occ.tile, ctx.clientData,
      [&](const Domain::Item *it, const Domain::ItemType *t, bool applyElev) {
        if (!isPreviewDrawableOccluderItem(t, ctx.clientData,
                                           ctx.technicalItems)) {
          return;
        }
        const int32_t elevPx =
            applyElev ? static_cast<int32_t>(std::lround(accumElev)) : 0;
        if (Services::Preview::itemOverlapsCoveredCells(
                *t, occ.worldPos, elevPx, *ctx.occlusionScratch)) {
          const auto pItem = makePreviewItemFromDomain(*it);
          Core::TileIndicatorType outInd = Core::TileIndicatorType::None;
          emitItemToAtlas(
              ctx,
              EmitItemToAtlasOptions{
                  .item = &pItem,
                  .worldPos = occ.worldPos,
                  .tileBasePx = tileBasePx,
                  .tint = glm::vec4(1.0f),
                  .applyElevation = applyElev,
                  .clipToCovered = true,
                  .preResolvedType = t,
                  .recordParts = recordParts,
                  .isOccluder = true,
                  .isPrimaryFootprint = false,
              },
              accumElev, dims, pending, outInd);
        } else if (applyElev && t->elevationPixels() > 0u) {
          accumElev = std::min(
              Config::Rendering::MAX_TILE_ELEVATION,
              accumElev + static_cast<float>(t->elevationPixels()));
        }
      });
}

void PreviewOverlayAtlasRenderer::emitPreviewTileEntry(
    const RenderContext &ctx, const PreviewRenderEntry &entry,
    const Services::Preview::PreviewTileData &tile, const glm::vec2 &tileBasePx,
    ImU32 baseTintU, const Rendering::SpriteDimensionsResolver &dims,
    bool recordParts, bool &pending) {
  if (recordParts && tile.is_primary_footprint) {
    ++resolved_parts_.primaryTileCount;
  }
  auto &types = tile_item_types_scratch_;
  Rendering::ResolvedTileHooks hooks;
  resolvePreviewTileItemsAndHooks(tile, ctx.clientData, types, hooks);

  float accumElev = 0.0f;
  float zeroElev = 0.0f;
  walkPreviewTileLayers(
      tile, types,
      [&](size_t i, bool applyElev) {
        Core::TileIndicatorType outInd = Core::TileIndicatorType::None;
        const auto &item = tile.items[i];
        const glm::vec4 itemTint = unpackPreviewImU32Tint(
            resolvePreviewItemTintU32(tile, item.role, baseTintU,
                                      ctx.modernHighlight));
        float &elevRef = applyElev ? accumElev : zeroElev;
        emitItemToAtlas(
            ctx,
            EmitItemToAtlasOptions{
                .item = &item,
                .worldPos = entry.worldPos,
                .tileBasePx = tileBasePx,
                .tint = itemTint,
                .applyElevation = applyElev,
                .clipToCovered = false,
                .previewHookSouth = hooks.hook_south,
                .previewHookEast = hooks.hook_east,
                .replaceMapHooks = tile.replace_map_hooks,
                .preResolvedType = types[i],
                .recordParts = recordParts,
                .isOccluder = false,
                .isInvalid = tile.is_invalid,
                .isErasePreview = tile.is_erase_preview,
                .isPrimaryFootprint = tile.is_primary_footprint,
            },
            elevRef, dims, pending, outInd);
        if (outInd != Core::TileIndicatorType::None) {
          deferred_indicators_.push_back(
              {entry.worldPos, outInd, tile.is_invalid});
        }
      },
      [&]() {
        const float creatureElev =
            (tile.items.empty() && !tile.replace_map_hooks && ctx.map)
                ? Services::Preview::computeMapTileElevationPx(
                      ctx.map, entry.worldPos, ctx.clientData,
                      ctx.technicalItems)
                : std::min(accumElev, Config::Rendering::MAX_TILE_ELEVATION);
        deferred_creatures_.push_back(
            {entry.worldPos, entry.index, atlas_instances_.size(),
             creatureElev});
        if (recordParts) {
          bool creatureAnimated = false;
          if (computePreviewCreaturePartRects(
                  tile, entry.worldPos, tileBasePx, creatureElev, 1.0f,
                  ctx.zoom, ctx.map, ctx.clientData, ctx.animTicks,
                  ctx.animateItems, ctx.animateCreatures, dims,
                  item_parts_scratch_, creatureAnimated)) {
            const bool isAlert =
                tile.is_invalid ||
                tile.creature_role == Services::Preview::PreviewItemRole::Doomed;
            const bool isPrimary =
                !isAlert && isPreviewHighlightTargetRole(tile.creature_role);
            if (creatureAnimated) {
              atlas_has_animated_creatures_ = true;
              resolved_parts_.hasAnimatedCreatures = true;
              if (isPrimary || isAlert) {
                resolved_parts_.hasAnimatedPrimary = true;
              }
            }
            for (const auto &part : item_parts_scratch_) {
              resolved_parts_.parts.push_back(PreviewResolvedSpritePart{
                  .part = part,
                  .role = tile.creature_role,
                  .isOccluder = false,
                  .isInvalid = tile.is_invalid,
                  .isErasePreview = tile.is_erase_preview,
                  .isCreature = true,
                  .isPrimaryFootprint = tile.is_primary_footprint,
              });
            }
            resolved_parts_.hasAnyPrimaryTarget |= isPrimary;
            resolved_parts_.hasAnyAlertTarget |= isAlert;
          }
        }
      });
}

void PreviewOverlayAtlasRenderer::rebuildInstances(
    const RenderContext &ctx, const RebuildInstancesKey &key) {
  atlas_instances_.clear();
  deferred_indicators_.clear();
  deferred_creatures_.clear();
  resolved_parts_.clear();
  atlas_instances_.reserve(ctx.renderEntries.size() * 3u);
  if (key.recordParts) {
    resolved_parts_.parts.reserve(ctx.renderEntries.size() * 3u);
  }
  atlas_has_animated_items_ = false;
  atlas_has_animated_creatures_ = false;

  const ImU32 baseTintU = getPreviewStyleColor(ctx.style);
  const auto dims = makePreviewDimsResolver(ctx.spriteManager, ctx.clientData);
  bool pending = false;
  constexpr float kTs = Config::Rendering::TILE_SIZE;
  const float viewFloorOffset =
      Rendering::FloorIterator::getFloorOffset(ctx.viewFloor, ctx.viewFloor);

  for (const auto &entry : ctx.renderEntries) {
    const float floorShift =
        Rendering::FloorIterator::getFloorOffset(ctx.viewFloor,
                                                 entry.worldPos.z) -
        viewFloorOffset;
    const glm::vec2 tileBasePx(
        static_cast<float>(entry.worldPos.x - ctx.anchorWorldPos.x) * kTs -
            floorShift,
        static_cast<float>(entry.worldPos.y - ctx.anchorWorldPos.y) * kTs -
            floorShift);
    if (entry.isOccluder) {
      emitOccluderEntry(ctx, entry, tileBasePx, dims, key.recordParts, pending);
    } else {
      emitPreviewTileEntry(ctx, entry, ctx.tiles[entry.index], tileBasePx,
                           baseTintU, dims, key.recordParts, pending);
    }
  }

  const bool uploaded =
      ctx.gpuFrameContext != nullptr &&
      atlas_batch_.prepare(*ctx.gpuFrameContext, atlas_instances_);
  atlas_cache_valid_ = uploaded && (ctx.previewRevision != 0);
  atlas_has_pending_sprites_ = pending;
  atlas_has_clipped_occluders_ =
      ctx.occlusionScratch != nullptr && !ctx.occlusionScratch->occluders.empty();
  cached_modern_highlight_ = ctx.modernHighlight;
  cached_recorded_parts_ = key.recordParts;
  cached_lod_active_ = key.lodActive;
  cached_anim_zoom_active_ = key.animZoomActive;
  cached_clip_eps_world_px_ =
      computeCoveredCellClipEpsilonWorldPx(kTs, ctx.zoom);
  cached_preview_rev_ = ctx.previewRevision;
  cached_provider_id_ = ctx.providerId;
  cached_map_rev_ = key.mapRev;
  cached_atlas_ver_ = key.atlasVer;
  cached_sprite_gen_ = key.sprGen;
  cached_sprite_count_ = key.sprCount;
  cached_anim_bucket_ = key.itemAnimBucket;
  cached_creature_anim_bucket_ = key.creatureAnimBucket;
  cached_floor_ = ctx.viewFloor;
  cached_anchor_ = ctx.anchorWorldPos;
  cached_style_ = ctx.style;
  if (++resolved_parts_revision_ == 0u) {
    resolved_parts_revision_ = 1u;
  }
}

void PreviewOverlayAtlasRenderer::renderDeferredOverlays(
    const RenderContext &ctx) {
  const float tileSizePx = Config::Rendering::TILE_SIZE * ctx.zoom;
  const size_t totalInstances = atlas_batch_.getInstanceCount();
  const glm::vec2 anchorScreenPx = previewTileToScreen(
      {ctx.anchorWorldPos.x, ctx.anchorWorldPos.y,
       static_cast<int16_t>(ctx.viewFloor)},
      ctx.viewFloor, ctx.cameraPos, ctx.viewportPos, ctx.viewportSize,
      ctx.zoom);
  const int currentFrame = ImGui::GetFrameCount();
  if (currentFrame != cb_payload_frame_) {
    cb_payloads_.clear();
    cb_payload_frame_ = currentFrame;
  }

  const Rendering::AtlasManager *atlasMgr =
      &ctx.spriteManager->getAtlasManager();
  const ImDrawCallback resetCb =
      ImGui::GetPlatformIO().DrawCallback_ResetRenderState;
  const ImDrawCallback effectiveResetCb =
      (resetCb != nullptr) ? resetCb : ImDrawCallback_ResetRenderState;

  auto emitSlice = [&](size_t first, size_t count) {
    if (count == 0u || !ctx.gpuFrameContext || !atlasMgr ||
        !atlasMgr->getTextureHandle().isValid()) {
      return;
    }
    auto &slot = cb_payloads_.emplace_back(CallbackPayload{
        &atlas_batch_, ctx.gpuFrameContext, atlasMgr, anchorScreenPx,
        ctx.viewportPos, ctx.viewportSize, ctx.zoom, first, count});
    ctx.drawList->AddCallback(&PreviewOverlayAtlasRenderer::atlasBatchCallback,
                              &slot);
    ctx.drawList->AddCallback(effectiveResetCb, nullptr);
  };

  if (deferred_creatures_.empty()) {
    emitSlice(0u, totalInstances);
  } else {
    const ImU32 baseTint = getPreviewStyleColor(ctx.style);
    size_t cursor = 0u;
    for (const auto &cr : deferred_creatures_) {
      if (cr.instanceIndex > cursor && cursor < totalInstances) {
        const size_t end = std::min(cr.instanceIndex, totalInstances);
        emitSlice(cursor, end - cursor);
        cursor = end;
      }
      if (!ctx.clientData || !ctx.spriteCache ||
          cr.tileIndex >= ctx.tiles.size()) {
        continue;
      }
      const auto &tile = ctx.tiles[cr.tileIndex];
      const Domain::Outfit *outfit =
          resolvePreviewCreatureOutfit(tile, ctx.clientData);
      if (!outfit) {
        continue;
      }
      glm::vec2 sp = previewTileToScreen(cr.worldPos, ctx.viewFloor,
                                         ctx.cameraPos, ctx.viewportPos,
                                         ctx.viewportSize, ctx.zoom);
      if (!isPreviewInViewport(sp, ctx.viewportPos, ctx.viewportSize,
                               tileSizePx * 3.0f)) {
        continue;
      }
      const float elev = cr.elevationPx * ctx.zoom;
      sp.x -= elev;
      sp.y -= elev;
      const ImU32 tint = resolvePreviewItemTintU32(tile, tile.creature_role,
                                                   baseTint,
                                                   ctx.modernHighlight);
      outfit_renderer_.render(Rendering::OutfitRenderParams{
          .draw_list = ctx.drawList,
          .outfit = outfit,
          .client_data = ctx.clientData,
          .sprite_manager = ctx.spriteManager,
          .overlay_cache = ctx.spriteCache,
          .screen_pos = sp,
          .zoom = ctx.zoom,
          .direction = tile.creature_direction,
          .animation_frame = 0,
          .tint = tint,
          .animate_creatures =
              ctx.animateCreatures && ctx.animTicks != nullptr,
          .creature_elapsed_ms = ctx.animTicks ? ctx.animTicks->creature_ms : 0,
          .animate_items = ctx.animateItems && ctx.animTicks != nullptr,
          .item_elapsed_ms = ctx.animTicks ? ctx.animTicks->global_ms : 0,
          .world_pos = cr.worldPos,
          .fluid_mapping = resolvePreviewFluidMapping(ctx.map, ctx.clientData),
      });
    }
    if (cursor < totalInstances) {
      emitSlice(cursor, totalInstances - cursor);
    }
  }

  for (const auto &ind : deferred_indicators_) {
    const glm::vec2 sp = previewTileToScreen(ind.worldPos, ctx.viewFloor,
                                             ctx.cameraPos, ctx.viewportPos,
                                             ctx.viewportSize, ctx.zoom);
    if (!isPreviewInViewport(sp, ctx.viewportPos, ctx.viewportSize,
                             tileSizePx * 2.0f)) {
      continue;
    }
    UI::drawMapTileIndicator(ctx.drawList, ind.type, ImVec2(sp.x, sp.y),
                             ImVec2(sp.x + tileSizePx, sp.y + tileSizePx),
                             ind.isInvalid ? 0.45f : 0.60f);
  }
}

bool PreviewOverlayAtlasRenderer::tryRender(const RenderContext &ctx) {
  if (!ctx.spriteManager || !ctx.gpuFrameContext ||
      !atlas_batch_.isInitialized()) {
    return false;
  }
  if (ctx.renderEntries.empty()) {
    resolved_parts_.clear();
    return true;
  }
  const uint32_t mapRev = ctx.map ? ctx.map->getRevision() : 0u;
  const uint64_t atlasVer =
      ctx.spriteManager->getAtlasManager().getAtlasVersion();
  const uint64_t sprGen = ctx.spriteManager->getCacheGeneration();
  const size_t sprCount = ctx.spriteManager->getAtlasSpriteCount();
  const bool wantParts = ctx.modernHighlight || ctx.recordResolvedParts;
  const bool lodActive = Rendering::LODPolicy::isLodActive(ctx.zoom);
  const bool animZoomActive =
      ctx.zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  const int64_t itemAnimBucket =
      (ctx.animateItems && ctx.animTicks && animZoomActive && !lodActive)
          ? (ctx.animTicks->global_ms / 100)
          : 0;
  const int64_t creatureAnimBucket =
      (ctx.animateCreatures && ctx.animTicks && animZoomActive && !lodActive)
          ? (ctx.animTicks->creature_ms / 100)
          : 0;

  const float clipEpsWorldPx = computeCoveredCellClipEpsilonWorldPx(
      Config::Rendering::TILE_SIZE, ctx.zoom);
  const bool clipEpsMatches =
      !atlas_has_clipped_occluders_ ||
      cached_clip_eps_world_px_ == clipEpsWorldPx;
  const bool itemAnimMatches =
      !atlas_has_animated_items_ ||
      (cached_anim_bucket_ == itemAnimBucket &&
       cached_lod_active_ == lodActive &&
       cached_anim_zoom_active_ == animZoomActive);
  const bool creatureAnimMatches =
      !(wantParts && atlas_has_animated_creatures_) ||
      (cached_creature_anim_bucket_ == creatureAnimBucket &&
       cached_lod_active_ == lodActive &&
       cached_anim_zoom_active_ == animZoomActive);

  const bool cacheHit =
      !ctx.entriesRebuilt && atlas_cache_valid_ &&
      !atlas_has_pending_sprites_ && clipEpsMatches && itemAnimMatches &&
      creatureAnimMatches && ctx.previewRevision != 0 &&
      cached_preview_rev_ == ctx.previewRevision &&
      cached_provider_id_ == ctx.providerId && cached_map_rev_ == mapRev &&
      cached_atlas_ver_ == atlasVer && cached_sprite_gen_ == sprGen &&
      cached_sprite_count_ == sprCount && cached_floor_ == ctx.viewFloor &&
      cached_anchor_ == ctx.anchorWorldPos && cached_style_ == ctx.style &&
      cached_modern_highlight_ == ctx.modernHighlight &&
      (!wantParts || cached_recorded_parts_);

  if (!cacheHit) {
    rebuildInstances(ctx, RebuildInstancesKey{
                              .mapRev = mapRev,
                              .atlasVer = atlasVer,
                              .sprGen = sprGen,
                              .sprCount = sprCount,
                              .itemAnimBucket = itemAnimBucket,
                              .creatureAnimBucket = creatureAnimBucket,
                              .lodActive = lodActive,
                              .animZoomActive = animZoomActive,
                              .recordParts = wantParts,
                          });
  }

  renderDeferredOverlays(ctx);
  return true;
}

} // namespace MapEditor::Presentation
