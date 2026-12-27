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
#include "Services/Preview/PreviewInternalHelpers.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <utility>

namespace MapEditor::Presentation {

void PreviewOverlayAtlasRenderer::setShaderDirectory(
    std::filesystem::path shader_directory) {
  atlas_batch_.setShaderDirectory(std::move(shader_directory));
}

void PreviewOverlayAtlasRenderer::atlasBatchCallback(const ImDrawList *,
                                                     const ImDrawCmd *cmd) {
  const auto *p =
      static_cast<const CallbackPayload *>(cmd->UserCallbackData);
  if (!p || !p->batch || !p->atlas) {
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
  p->batch->drawRange(*p->atlas, mvp, scissor, disp_pos, fb_scale, fb_size,
                      p->first_instance, p->instance_count);
}

void PreviewOverlayAtlasRenderer::emitItemToAtlas(
    const RenderContext &ctx, const Services::Preview::PreviewItemData &item,
    const Domain::Position &worldPos, const glm::vec2 &tileBasePx,
    float &accumElev, const glm::vec4 &tint, bool applyElev, bool clipToCovered,
    const Domain::ItemType *preType, bool &outPending,
    Core::TileIndicatorType &outIndicator,
    const PreviewItemPatternLayout &layout) {
  outIndicator = Core::TileIndicatorType::None;
  if (item.itemId == 0) {
    return;
  }
  const auto *itemType =
      preType ? preType : ctx.clientData->getItemTypeByServerId(item.itemId);
  if (!itemType) {
    return;
  }
  const auto techInd = UI::Utils::resolveItemIndicator(
      itemType, ctx.clientData, ctx.technicalItems);
  if (techInd != Core::TileIndicatorType::None) {
    outIndicator = techInd;
    return;
  }
  if (itemType->sprite_ids.empty()) {
    return;
  }

  constexpr float kTs = Config::Rendering::TILE_SIZE;
  constexpr float kMaxElev = Config::Rendering::MAX_TILE_ELEVATION;
  const float elevOffset =
      applyElev ? std::min(accumElev + item.elevationOffset, kMaxElev) : 0.0f;
  const float seX = tileBasePx.x + kTs -
                    static_cast<float>(itemType->draw_offset_x) - elevOffset;
  const float seY = tileBasePx.y + kTs -
                    static_cast<float>(itemType->draw_offset_y) - elevOffset;

  layoutPreviewMultiCellItem(
      *itemType, layout, seX, seY, 1.0f, multi_cell_scratch_,
      [&](uint32_t sid, int &outW, int &outH) -> const Rendering::AtlasRegion * {
        const Rendering::AtlasRegion *reg =
            ctx.spriteManager->getSpriteRegion(sid);
        if (!reg) {
          if (ctx.spriteManager->isLoading(sid)) {
            outPending = true;
          }
          return nullptr;
        }
        outW = reg->pixel_width;
        outH = reg->pixel_height;
        return reg;
      },
      [&](const Rendering::AtlasRegion *reg, float cellSeX, float cellSeY) {
        const float w = static_cast<float>(reg->pixel_width);
        const float h = static_cast<float>(reg->pixel_height);
        const float dx = cellSeX - w;
        const float dy = cellSeY - h;
        if (clipToCovered) {
          forEachCoveredCellClip(
              dx, dy, w, h, tileBasePx, kTs,
              computeCoveredCellClipEpsilonWorldPx(kTs, ctx.zoom), false,
              worldPos, *ctx.occlusionScratch,
              [&](float rx0, float ry0, float rx1, float ry1, float fu0,
                  float fv0, float fu1, float fv1) {
                Rendering::SpriteInstance inst{};
                inst.x = rx0;
                inst.y = ry0;
                inst.w = rx1 - rx0;
                inst.h = ry1 - ry0;
                inst.u_min = reg->u_min + (reg->u_max - reg->u_min) * fu0;
                inst.v_min = reg->v_min + (reg->v_max - reg->v_min) * fv0;
                inst.u_max = reg->u_min + (reg->u_max - reg->u_min) * fu1;
                inst.v_max = reg->v_min + (reg->v_max - reg->v_min) * fv1;
                inst.r = tint.r;
                inst.g = tint.g;
                inst.b = tint.b;
                inst.a = tint.a;
                inst.atlas_layer = static_cast<float>(reg->atlas_index);
                atlas_instances_.push_back(inst);
              });
        } else {
          Rendering::SpriteInstance inst{};
          inst.x = dx;
          inst.y = dy;
          inst.w = w;
          inst.h = h;
          inst.u_min = reg->u_min;
          inst.v_min = reg->v_min;
          inst.u_max = reg->u_max;
          inst.v_max = reg->v_max;
          inst.r = tint.r;
          inst.g = tint.g;
          inst.b = tint.b;
          inst.a = tint.a;
          inst.atlas_layer = static_cast<float>(reg->atlas_index);
          atlas_instances_.push_back(inst);
        }
      });

  if (applyElev && itemType->hasElevation()) {
    accumElev =
        std::min(kMaxElev, accumElev + static_cast<float>(itemType->elevation));
  }
}

void PreviewOverlayAtlasRenderer::emitOccluderEntry(
    const RenderContext &ctx, const PreviewRenderEntry &entry,
    const glm::vec2 &tileBasePx, bool &pending) {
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
          const auto layout = resolvePreviewItemPatternLayout(
              pItem, *t, occ.worldPos, ctx.map, ctx.clientData, ctx.animTicks,
              ctx.animateItems, false, false, 0, false);
          emitItemToAtlas(ctx, pItem, occ.worldPos, tileBasePx, accumElev,
                          glm::vec4(1.0f), applyElev, true, t, pending, outInd,
                          layout);
        } else if (applyElev && t->hasElevation()) {
          accumElev = std::min(Config::Rendering::MAX_TILE_ELEVATION,
                               accumElev + static_cast<float>(t->elevation));
        }
      });
}

void PreviewOverlayAtlasRenderer::emitPreviewTileEntry(
    const RenderContext &ctx, const PreviewRenderEntry &entry,
    const Services::Preview::PreviewTileData &tile, const glm::vec2 &tileBasePx,
    ImU32 baseTintU, bool &pending) {
  const glm::vec4 tileTint =
      unpackPreviewImU32Tint(resolvePreviewTileTintU32(tile, baseTintU));
  auto &types = multi_cell_scratch_.tileItemTypes;
  Rendering::ResolvedTileHooks hooks;
  resolvePreviewTileItemsAndHooks(tile, ctx.clientData, types, hooks);

  float accumElev = 0.0f;
  float zeroElev = 0.0f;
  walkPreviewTileLayers(
      tile, types,
      [&](size_t i, bool applyElev) {
        Core::TileIndicatorType outInd = Core::TileIndicatorType::None;
        const auto layout =
            types[i]
                ? resolvePreviewItemPatternLayout(
                      tile.items[i], *types[i], entry.worldPos, ctx.map,
                      ctx.clientData, ctx.animTicks, ctx.animateItems,
                      hooks.hook_south, hooks.hook_east,
                      hooks.wall_hook_fallback, tile.replace_map_hooks)
                : PreviewItemPatternLayout{};
        float &elevRef = applyElev ? accumElev : zeroElev;
        emitItemToAtlas(ctx, tile.items[i], entry.worldPos, tileBasePx, elevRef,
                        tileTint, applyElev, false, types[i], pending, outInd,
                        layout);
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
      });
}

void PreviewOverlayAtlasRenderer::rebuildInstances(const RenderContext &ctx,
                                                   uint32_t mapRev,
                                                   uint64_t atlasVer,
                                                   uint64_t sprGen,
                                                   size_t sprCount,
                                                   int64_t animBucket) {
  atlas_instances_.clear();
  deferred_indicators_.clear();
  deferred_creatures_.clear();
  atlas_instances_.reserve(ctx.renderEntries.size() * 3u);

  const ImU32 baseTintU = getPreviewStyleColor(ctx.style);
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
      emitOccluderEntry(ctx, entry, tileBasePx, pending);
    } else {
      emitPreviewTileEntry(ctx, entry, ctx.tiles[entry.index], tileBasePx,
                           baseTintU, pending);
    }
  }

  atlas_batch_.uploadInstances(atlas_instances_);
  atlas_cache_valid_ = (ctx.previewRevision != 0);
  atlas_has_pending_sprites_ = pending;
  atlas_has_clipped_occluders_ =
      ctx.occlusionScratch != nullptr && !ctx.occlusionScratch->occluders.empty();
  cached_clip_eps_world_px_ =
      computeCoveredCellClipEpsilonWorldPx(kTs, ctx.zoom);
  cached_preview_rev_ = ctx.previewRevision;
  cached_provider_id_ = ctx.providerId;
  cached_map_rev_ = mapRev;
  cached_atlas_ver_ = atlasVer;
  cached_sprite_gen_ = sprGen;
  cached_sprite_count_ = sprCount;
  cached_anim_bucket_ = animBucket;
  cached_floor_ = ctx.viewFloor;
  cached_anchor_ = ctx.anchorWorldPos;
  cached_style_ = ctx.style;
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

  auto emitSlice = [&](size_t first, size_t count) {
    if (count == 0u) {
      return;
    }
    auto &slot = cb_payloads_.emplace_back(CallbackPayload{
        &atlas_batch_, &ctx.spriteManager->getAtlasManager(), anchorScreenPx,
        ctx.viewportPos, ctx.viewportSize, ctx.zoom, first, count});
    ctx.drawList->AddCallback(&PreviewOverlayAtlasRenderer::atlasBatchCallback,
                              &slot);
    ctx.drawList->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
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
      const ImU32 tint = resolvePreviewTileTintU32(tile, baseTint);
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
  if (!ctx.spriteManager || !atlas_batch_.ensureInitialized()) {
    return false;
  }
  if (ctx.renderEntries.empty()) {
    return true;
  }
  const uint32_t mapRev = ctx.map ? ctx.map->getRevision() : 0u;
  const uint64_t atlasVer =
      ctx.spriteManager->getAtlasManager().getAtlasVersion();
  const uint64_t sprGen = ctx.spriteManager->getCacheGeneration();
  const size_t sprCount = ctx.spriteManager->getAtlasSpriteCount();
  const int64_t animBucket =
      (ctx.animateItems && ctx.animTicks) ? (ctx.animTicks->global_ms / 100) : 0;

  const float clipEpsWorldPx = computeCoveredCellClipEpsilonWorldPx(
      Config::Rendering::TILE_SIZE, ctx.zoom);
  const bool clipEpsMatches =
      !atlas_has_clipped_occluders_ ||
      cached_clip_eps_world_px_ == clipEpsWorldPx;

  const bool cacheHit =
      !ctx.entriesRebuilt && atlas_cache_valid_ &&
      !atlas_has_pending_sprites_ && clipEpsMatches &&
      ctx.previewRevision != 0 &&
      cached_preview_rev_ == ctx.previewRevision &&
      cached_provider_id_ == ctx.providerId && cached_map_rev_ == mapRev &&
      cached_atlas_ver_ == atlasVer && cached_sprite_gen_ == sprGen &&
      cached_sprite_count_ == sprCount && cached_anim_bucket_ == animBucket &&
      cached_floor_ == ctx.viewFloor && cached_anchor_ == ctx.anchorWorldPos &&
      cached_style_ == ctx.style;

  if (!cacheHit) {
    rebuildInstances(ctx, mapRev, atlasVer, sprGen, sprCount, animBucket);
  }

  renderDeferredOverlays(ctx);
  return true;
}

} // namespace MapEditor::Presentation
