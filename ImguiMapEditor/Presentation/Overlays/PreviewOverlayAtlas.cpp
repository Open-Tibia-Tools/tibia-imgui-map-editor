#include "PreviewOverlay.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/Preview/PreviewInternalHelpers.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace MapEditor::Rendering {

namespace {

void pushRegionClippedToCoveredCells(
    std::vector<SpriteInstance> &out, const AtlasRegion &reg,
    float drawX, float drawY, float w, float h, const glm::vec4 &tint,
    const Domain::Position &worldPos, const glm::vec2 &tileBasePx,
    const Services::Preview::PreviewOcclusionScratch &scratch) {
  constexpr float kTs = Config::Rendering::TILE_SIZE;
  if (w <= 0.0f || h <= 0.0f) return;
  const int32_t txMin = worldPos.x + static_cast<int32_t>(std::floor((drawX + 0.5f - tileBasePx.x) / kTs));
  const int32_t txMax = worldPos.x + static_cast<int32_t>(std::floor((drawX + w - 0.5f - tileBasePx.x) / kTs));
  const int32_t tyMin = worldPos.y + static_cast<int32_t>(std::floor((drawY + 0.5f - tileBasePx.y) / kTs));
  const int32_t tyMax = worldPos.y + static_cast<int32_t>(std::floor((drawY + h - 0.5f - tileBasePx.y) / kTs));
  if (txMax < txMin || tyMax < tyMin || (txMax - txMin) > 8 || (tyMax - tyMin) > 8) return;
  for (int32_t ty = tyMin; ty <= tyMax; ++ty) {
    for (int32_t tx = txMin; tx <= txMax; ++tx) {
      if (!scratch.isCoveredCellOccludedBy(tx, ty, worldPos.z, worldPos.x, worldPos.y)) continue;
      const float cx0 = tileBasePx.x + static_cast<float>(tx - worldPos.x) * kTs;
      const float cy0 = tileBasePx.y + static_cast<float>(ty - worldPos.y) * kTs;
      const float rx0 = std::max(drawX, cx0), rx1 = std::min(drawX + w, cx0 + kTs);
      const float ry0 = std::max(drawY, cy0), ry1 = std::min(drawY + h, cy0 + kTs);
      if (rx1 <= rx0 || ry1 <= ry0) continue;
      const float fu0 = (rx0 - drawX) / w, fv0 = (ry0 - drawY) / h;
      const float fu1 = (rx1 - drawX) / w, fv1 = (ry1 - drawY) / h;
      SpriteInstance inst{};
      inst.x = rx0; inst.y = ry0; inst.w = rx1 - rx0; inst.h = ry1 - ry0;
      inst.u_min = reg.u_min + (reg.u_max - reg.u_min) * fu0;
      inst.v_min = reg.v_min + (reg.v_max - reg.v_min) * fv0;
      inst.u_max = reg.u_min + (reg.u_max - reg.u_min) * fu1;
      inst.v_max = reg.v_min + (reg.v_max - reg.v_min) * fv1;
      inst.r = tint.r; inst.g = tint.g; inst.b = tint.b; inst.a = tint.a;
      inst.atlas_layer = static_cast<float>(reg.atlas_index);
      out.push_back(inst);
    }
  }
}

void emitItemToAtlas(
    std::vector<SpriteInstance> &out, Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager,
    const Services::TechnicalItemRegistry *techItems,
    const Services::Preview::PreviewItemData &item,
    const Domain::Position &worldPos, const glm::vec2 &tileBasePx,
    float &accumElev, const glm::vec4 &tint, bool applyElev,
    bool clipToCovered, const Domain::ItemType *preType,
    const Services::Preview::PreviewOcclusionScratch &scratch,
    bool &outPending, Core::TileIndicatorType &outIndicator,
    const PreviewOverlay::ItemPatternLayout &layout) {
  outIndicator = Core::TileIndicatorType::None;
  if (item.itemId == 0) return;
  const auto *itemType =
      preType ? preType : clientData->getItemTypeByServerId(item.itemId);
  if (!itemType) return;
  const auto techInd = UI::Utils::resolveItemIndicator(itemType, clientData, techItems);
  if (techInd != Core::TileIndicatorType::None) {
    outIndicator = techInd;
    return;
  }
  if (itemType->sprite_ids.empty()) return;

  constexpr float kTs = Config::Rendering::TILE_SIZE;
  constexpr float kMaxElev = Config::Rendering::MAX_TILE_ELEVATION;
  const float elevOffset =
      applyElev ? std::min(accumElev + item.elevationOffset, kMaxElev) : 0.0f;

  const int width = layout.width;
  const int height = layout.height;
  const int layers = layout.layers;
  const size_t patternOffset = layout.patternOffset;
  const float seX = tileBasePx.x + kTs - static_cast<float>(itemType->draw_offset_x) - elevOffset;
  const float seY = tileBasePx.y + kTs - static_cast<float>(itemType->draw_offset_y) - elevOffset;

  constexpr size_t kStackSlots = 256;
  constexpr size_t kStackAxes = 16;
  std::array<const AtlasRegion *, kStackSlots> stackRegs{};
  std::vector<const AtlasRegion *> heapRegs;
  const size_t total = static_cast<size_t>(width) * height * layers;
  const AtlasRegion **regs = stackRegs.data();
  if (total > kStackSlots) {
    heapRegs.assign(total, nullptr);
    regs = heapRegs.data();
  }
  std::array<int, kStackAxes> stackW{};
  std::array<int, kStackAxes> stackH{};
  std::vector<int> heapW;
  std::vector<int> heapH;
  int *colWidths = stackW.data();
  int *rowHeights = stackH.data();
  if (width > static_cast<int>(kStackAxes)) {
    heapW.assign(static_cast<size_t>(width), 32);
    colWidths = heapW.data();
  } else {
    std::fill(stackW.begin(), stackW.begin() + width, 32);
  }
  if (height > static_cast<int>(kStackAxes)) {
    heapH.assign(static_cast<size_t>(height), 32);
    rowHeights = heapH.data();
  } else {
    std::fill(stackH.begin(), stackH.begin() + height, 32);
  }

  for (int cy = 0; cy < height; ++cy) {
    for (int cx = 0; cx < width; ++cx) {
      for (int layer = 0; layer < layers; ++layer) {
        size_t idx = ((patternOffset + layer) * height + cy) * width + cx;
        if (idx >= itemType->sprite_ids.size()) idx %= itemType->sprite_ids.size();
        const uint32_t sid = itemType->sprite_ids[idx];
        if (sid == 0) continue;
        const AtlasRegion *reg = spriteManager->getSpriteRegion(sid);
        if (!reg) {
          if (spriteManager->isLoading(sid)) outPending = true;
          continue;
        }
        colWidths[cx] = std::max(colWidths[cx], reg->pixel_width);
        rowHeights[cy] = std::max(rowHeights[cy], reg->pixel_height);
        regs[(static_cast<size_t>(cy) * width + cx) * layers + layer] = reg;
      }
    }
  }

  float yOff = 0.0f;
  for (int cy = 0; cy < height; ++cy) {
    const float cellSeY = seY - yOff;
    float xOff = 0.0f;
    for (int cx = 0; cx < width; ++cx) {
      const float cellSeX = seX - xOff;
      for (int layer = 0; layer < layers; ++layer) {
        const AtlasRegion *reg = regs[(static_cast<size_t>(cy) * width + cx) * layers + layer];
        if (!reg) continue;
        const float w = static_cast<float>(reg->pixel_width);
        const float h = static_cast<float>(reg->pixel_height);
        const float dx = cellSeX - w;
        const float dy = cellSeY - h;
        if (clipToCovered) {
          pushRegionClippedToCoveredCells(out, *reg, dx, dy, w, h, tint,
                                          worldPos, tileBasePx, scratch);
        } else {
          SpriteInstance inst{};
          inst.x = dx; inst.y = dy; inst.w = w; inst.h = h;
          inst.u_min = reg->u_min; inst.v_min = reg->v_min;
          inst.u_max = reg->u_max; inst.v_max = reg->v_max;
          inst.r = tint.r; inst.g = tint.g; inst.b = tint.b; inst.a = tint.a;
          inst.atlas_layer = static_cast<float>(reg->atlas_index);
          out.push_back(inst);
        }
      }
      xOff += static_cast<float>(colWidths[cx]);
    }
    yOff += static_cast<float>(rowHeights[cy]);
  }

  if (applyElev && itemType->hasElevation()) {
    accumElev = std::min(kMaxElev, accumElev + static_cast<float>(itemType->elevation));
  }
}

} // namespace

void PreviewOverlay::atlasBatchCallback(const ImDrawList *,
                                        const ImDrawCmd *cmd) {
  const auto *p = static_cast<const AtlasCallbackPayload *>(cmd->UserCallbackData);
  if (!p || !p->batch || !p->atlas) return;
  ImDrawData *dd = ImGui::GetDrawData();
  if (!dd || dd->DisplaySize.x <= 0.0f || dd->DisplaySize.y <= 0.0f) return;

  const glm::vec2 disp_pos(dd->DisplayPos.x, dd->DisplayPos.y);
  const glm::vec2 disp_size(dd->DisplaySize.x, dd->DisplaySize.y);
  const glm::vec2 fb_scale(dd->FramebufferScale.x, dd->FramebufferScale.y);
  const glm::ivec2 fb_size(static_cast<int>(std::lround(disp_size.x * fb_scale.x)),
                           static_cast<int>(std::lround(disp_size.y * fb_scale.y)));

  const glm::ivec4 scissor(
      static_cast<int>(std::floor(std::max(p->vp_pos.x, cmd->ClipRect.x))),
      static_cast<int>(std::floor(std::max(p->vp_pos.y, cmd->ClipRect.y))),
      static_cast<int>(std::ceil(std::min(p->vp_pos.x + p->vp_size.x, cmd->ClipRect.z))),
      static_cast<int>(std::ceil(std::min(p->vp_pos.y + p->vp_size.y, cmd->ClipRect.w))));

  glm::mat4 mvp = glm::ortho(disp_pos.x, disp_pos.x + disp_size.x,
                             disp_pos.y + disp_size.y, disp_pos.y, -1.0f, 1.0f);
  mvp = glm::translate(mvp, glm::vec3(p->anchor_screen_px.x, p->anchor_screen_px.y, 0.0f));
  mvp = glm::scale(mvp, glm::vec3(p->zoom, p->zoom, 1.0f));
  p->batch->drawRange(*p->atlas, mvp, scissor, disp_pos, fb_scale, fb_size,
                      p->first_instance, p->instance_count);
}

void PreviewOverlay::emitOccluderEntryToAtlas(
    const RenderEntry &entry, const glm::vec2 &tileBasePx,
    Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, const Domain::ChunkedMap *map,
    const AnimationTicks *animTicks, bool animateItems, bool &pending) {
  const auto &occ = occlusion_scratch_.occluders[entry.index];
  if (!occ.tile) return;

  float accumElev = 0.0f;
  auto drawOcc = [&](const Domain::Item *it, const Domain::ItemType *t,
                     bool applyElev) {
    if (!t) return;
    const auto techInd =
        UI::Utils::resolveItemIndicator(t, clientData, technical_items_);
    if (techInd != Core::TileIndicatorType::None) {
      atlas_deferred_indicators_.push_back({occ.worldPos, techInd, false});
      return;
    }
    if (!t->isValidForRendering() || t->sprite_ids.empty()) return;
    const int32_t elevPx =
        applyElev ? static_cast<int32_t>(std::lround(accumElev)) : 0;
    if (Services::Preview::itemOverlapsCoveredCells(*t, occ.worldPos, elevPx,
                                                    occlusion_scratch_)) {
      Services::Preview::PreviewItemData pItem(it->getServerId(),
                                               it->getSubtype());
      Core::TileIndicatorType outInd = Core::TileIndicatorType::None;
      const auto layout = resolveItemPatternLayout(
          pItem, *t, occ.worldPos, map, clientData, animTicks, animateItems,
          false, false, 0, false);
      emitItemToAtlas(atlas_instances_, clientData, spriteManager,
                      technical_items_, pItem, occ.worldPos, tileBasePx,
                      accumElev, glm::vec4(1.0f), applyElev, true, t,
                      occlusion_scratch_, pending, outInd, layout);
      if (outInd != Core::TileIndicatorType::None) {
        atlas_deferred_indicators_.push_back({occ.worldPos, outInd, false});
      }
    } else if (applyElev && t->hasElevation()) {
      accumElev = std::min(Config::Rendering::MAX_TILE_ELEVATION,
                           accumElev + static_cast<float>(t->elevation));
    }
  };

  if (const auto *g = occ.tile->getGround()) {
    const auto *t = g->getType()
                        ? g->getType()
                        : clientData->getItemTypeByServerId(g->getServerId());
    drawOcc(g, t, true);
  }
  for (int layer = 1; layer <= 2; ++layer) {
    for (const auto &it : occ.tile->getItems()) {
      if (!it) continue;
      const auto *t = it->getType()
                          ? it->getType()
                          : clientData->getItemTypeByServerId(it->getServerId());
      if (t && Services::Preview::classifyItemRenderLayer(t) == layer) {
        drawOcc(it.get(), t, true);
      }
    }
  }
  for (const auto &it : occ.tile->getItems()) {
    if (!it) continue;
    const auto *t = it->getType()
                        ? it->getType()
                        : clientData->getItemTypeByServerId(it->getServerId());
    if (t && Services::Preview::classifyItemRenderLayer(t) == 3) {
      drawOcc(it.get(), t, false);
    }
  }
}

void PreviewOverlay::emitPreviewTileEntryToAtlas(
    const RenderEntry &entry, const Services::Preview::PreviewTileData &tile,
    const glm::vec2 &tileBasePx, ImU32 baseTintU,
    Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, const Domain::ChunkedMap *map,
    const AnimationTicks *animTicks, bool animateItems, bool &pending) {
  const glm::vec4 tileTint = unpackImU32Tint(resolveTileTintU32(tile, baseTintU));
  const size_t n = tile.items.size();
  std::array<const Domain::ItemType *, 32> sTypes{};
  std::vector<const Domain::ItemType *> hTypes;
  const Domain::ItemType **types = sTypes.data();
  if (n > sTypes.size()) {
    hTypes.assign(n, nullptr);
    types = hTypes.data();
  }
  ResolvedTileHooks hooks;
  for (size_t i = 0; i < n; ++i) {
    const auto &it = tile.items[i];
    const auto *t = (clientData && it.itemId != 0)
                        ? clientData->getItemTypeByServerId(it.itemId)
                        : nullptr;
    types[i] = t;
    hooks.accumulate(t, it.itemId, clientData);
  }

  auto emitLayerItem = [&](size_t i, float &elev, bool applyElev) {
    Core::TileIndicatorType outInd = Core::TileIndicatorType::None;
    const auto layout =
        types[i]
            ? resolveItemPatternLayout(
                  tile.items[i], *types[i], entry.worldPos, map, clientData,
                  animTicks, animateItems, hooks.hook_south, hooks.hook_east,
                  hooks.wall_hook_fallback, tile.replace_map_hooks)
            : ItemPatternLayout{};
    emitItemToAtlas(atlas_instances_, clientData, spriteManager,
                    technical_items_, tile.items[i], entry.worldPos, tileBasePx,
                    elev, tileTint, applyElev, false, types[i],
                    occlusion_scratch_, pending, outInd, layout);
    if (outInd != Core::TileIndicatorType::None) {
      atlas_deferred_indicators_.push_back(
          {entry.worldPos, outInd, tile.is_invalid});
    }
  };

  float accumElev = 0.0f;
  for (int layer = 0; layer <= 2; ++layer) {
    for (size_t i = 0; i < n; ++i) {
      if (Services::Preview::classifyItemRenderLayer(types[i]) == layer) {
        emitLayerItem(i, accumElev, true);
      }
    }
  }
  if (tile.creature_name.has_value()) {
    atlas_deferred_creatures_.push_back(
        {entry.worldPos, entry.index, atlas_instances_.size(),
         std::min(accumElev, Config::Rendering::MAX_TILE_ELEVATION)});
  }
  float zeroElev = 0.0f;
  for (size_t i = 0; i < n; ++i) {
    if (Services::Preview::classifyItemRenderLayer(types[i]) == 3) {
      emitLayerItem(i, zeroElev, false);
    }
  }
}

void PreviewOverlay::rebuildAtlasInstances(
    Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager,
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const Domain::Position &anchorWorldPos, int viewFloor,
    Services::Preview::PreviewStyle style, const Domain::ChunkedMap *map,
    const AnimationTicks *animTicks, bool animateItems, uint32_t mapRev,
    uint64_t atlasVer, uint64_t sprGen, size_t sprCount, int64_t animBucket,
    uint64_t previewRevision) {
  atlas_instances_.clear();
  atlas_deferred_indicators_.clear();
  atlas_deferred_creatures_.clear();
  atlas_instances_.reserve(render_entries_.size() * 3u);

  const ImU32 baseTintU = getStyleColor(style);
  bool pending = false;
  constexpr float kTs = Config::Rendering::TILE_SIZE;
  const float viewFloorOffset =
      FloorIterator::getFloorOffset(viewFloor, viewFloor);

  for (const auto &entry : render_entries_) {
    const float floorShift =
        FloorIterator::getFloorOffset(viewFloor, entry.worldPos.z) -
        viewFloorOffset;
    const glm::vec2 tileBasePx(
        static_cast<float>(entry.worldPos.x - anchorWorldPos.x) * kTs -
            floorShift,
        static_cast<float>(entry.worldPos.y - anchorWorldPos.y) * kTs -
            floorShift);
    if (entry.isOccluder) {
      emitOccluderEntryToAtlas(entry, tileBasePx, clientData, spriteManager,
                               map, animTicks, animateItems, pending);
    } else {
      emitPreviewTileEntryToAtlas(entry, tiles[entry.index], tileBasePx,
                                  baseTintU, clientData, spriteManager, map,
                                  animTicks, animateItems, pending);
    }
  }

  atlas_batch_.uploadInstances(atlas_instances_);
  atlas_cache_valid_ = (previewRevision != 0);
  atlas_has_pending_sprites_ = pending;
  atlas_cached_preview_rev_ = previewRevision;
  atlas_cached_map_rev_ = mapRev;
  atlas_cached_atlas_ver_ = atlasVer;
  atlas_cached_sprite_gen_ = sprGen;
  atlas_cached_sprite_count_ = sprCount;
  atlas_cached_anim_bucket_ = animBucket;
  atlas_cached_floor_ = viewFloor;
  atlas_cached_anchor_ = anchorWorldPos;
  atlas_cached_style_ = style;
}

void PreviewOverlay::renderDeferredAtlasOverlays(
    ImDrawList *drawList, Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, OverlaySpriteCache *spriteCache,
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const Domain::Position &anchorWorldPos, int viewFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom,
    Services::Preview::PreviewStyle style, const AnimationTicks *animTicks,
    bool animateCreatures) {
  const float tileSizePx = Config::Rendering::TILE_SIZE * zoom;
  const size_t totalInstances = atlas_batch_.getInstanceCount();
  const glm::vec2 anchorScreenPx = tileToScreen(
      {anchorWorldPos.x, anchorWorldPos.y, static_cast<int16_t>(viewFloor)},
      viewFloor, cameraPos, viewportPos, viewportSize, zoom);
  auto emitSlice = [&](size_t first, size_t count, AtlasCallbackPayload &slot) {
    if (count == 0u) return;
    slot = {&atlas_batch_, &spriteManager->getAtlasManager(), anchorScreenPx,
            viewportPos, viewportSize, zoom, first, count};
    drawList->AddCallback(&PreviewOverlay::atlasBatchCallback, &slot);
    drawList->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
  };

  if (atlas_deferred_creatures_.empty()) {
    emitSlice(0u, totalInstances, atlas_cb_payload_);
  } else {
    atlas_cb_payloads_.clear();
    atlas_cb_payloads_.reserve(atlas_deferred_creatures_.size() + 1u);
    const ImU32 baseTint = getStyleColor(style);
    size_t cursor = 0u;
    for (const auto &cr : atlas_deferred_creatures_) {
      if (cr.instanceIndex > cursor && cursor < totalInstances) {
        const size_t end = std::min(cr.instanceIndex, totalInstances);
        atlas_cb_payloads_.emplace_back();
        emitSlice(cursor, end - cursor, atlas_cb_payloads_.back());
        cursor = end;
      }
      if (!clientData || !spriteCache || cr.tileIndex >= tiles.size()) continue;
      const auto &tile = tiles[cr.tileIndex];
      if (!tile.creature_name.has_value()) continue;
      glm::vec2 sp = tileToScreen(cr.worldPos, viewFloor, cameraPos, viewportPos,
                                  viewportSize, zoom);
      if (!isInViewport(sp, viewportPos, viewportSize, tileSizePx * 3.0f)) continue;
      const Domain::Outfit *outfit = nullptr;
      if (tile.creature_outfit.has_value() &&
          (tile.creature_outfit->lookType > 0 ||
           tile.creature_outfit->lookItem > 0)) {
        outfit = &*tile.creature_outfit;
      } else if (const Domain::CreatureType *ct =
                     clientData->getCreatureType(*tile.creature_name);
                 ct && (ct->outfit.lookType > 0 || ct->outfit.lookItem > 0)) {
        outfit = &ct->outfit;
      }
      if (!outfit) continue;
      const float elev = cr.elevationPx * zoom;
      sp.x -= elev;
      sp.y -= elev;
      const ImU32 tint = resolveTileTintU32(tile, baseTint);
      outfit_renderer_.render(drawList, *outfit, clientData, spriteManager,
                              spriteCache, sp, zoom, tile.creature_direction, 0,
                              tint, animateCreatures && animTicks != nullptr,
                              animTicks ? animTicks->creature_ms : 0);
    }
    if (cursor < totalInstances) {
      atlas_cb_payloads_.emplace_back();
      emitSlice(cursor, totalInstances - cursor, atlas_cb_payloads_.back());
    }
  }
  for (const auto &ind : atlas_deferred_indicators_) {
    const glm::vec2 sp = tileToScreen(ind.worldPos, viewFloor, cameraPos,
                                      viewportPos, viewportSize, zoom);
    if (!isInViewport(sp, viewportPos, viewportSize, tileSizePx * 2.0f)) continue;
    UI::drawMapTileIndicator(drawList, ind.type, ImVec2(sp.x, sp.y),
                             ImVec2(sp.x + tileSizePx, sp.y + tileSizePx),
                             ind.isInvalid ? 0.45f : 0.60f);
  }
}

bool PreviewOverlay::tryRenderSpritesAtlasBatch(
    ImDrawList *drawList, Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, OverlaySpriteCache *spriteCache,
    const std::vector<Services::Preview::PreviewTileData> &tiles,
    const Domain::Position &anchorWorldPos, int viewFloor,
    const glm::vec2 &cameraPos, const glm::vec2 &viewportPos,
    const glm::vec2 &viewportSize, float zoom,
    Services::Preview::PreviewStyle style, const Domain::ChunkedMap *map,
    const AnimationTicks *animTicks, bool animateItems, bool animateCreatures,
    uint64_t previewRevision, bool entriesRebuilt) {
  if (!spriteManager || !atlas_batch_.ensureInitialized()) {
    return false;
  }
  if (render_entries_.empty()) {
    return true;
  }
  const uint32_t mapRev = map ? map->getRevision() : 0u;
  const uint64_t atlasVer = spriteManager->getAtlasManager().getAtlasVersion();
  const uint64_t sprGen = spriteManager->getCacheGeneration();
  const size_t sprCount = spriteManager->getAtlasSpriteCount();
  const int64_t animBucket =
      (animateItems && animTicks) ? (animTicks->global_ms / 100) : 0;

  const bool cacheHit =
      !entriesRebuilt && atlas_cache_valid_ && !atlas_has_pending_sprites_ &&
      previewRevision != 0 && atlas_cached_preview_rev_ == previewRevision &&
      atlas_cached_map_rev_ == mapRev && atlas_cached_atlas_ver_ == atlasVer &&
      atlas_cached_sprite_gen_ == sprGen &&
      atlas_cached_sprite_count_ == sprCount &&
      atlas_cached_anim_bucket_ == animBucket &&
      atlas_cached_floor_ == viewFloor &&
      atlas_cached_anchor_ == anchorWorldPos && atlas_cached_style_ == style;

  if (!cacheHit) {
    rebuildAtlasInstances(clientData, spriteManager, tiles, anchorWorldPos,
                          viewFloor, style, map, animTicks, animateItems,
                          mapRev, atlasVer, sprGen, sprCount, animBucket,
                          previewRevision);
  }

  renderDeferredAtlasOverlays(drawList, clientData, spriteManager, spriteCache,
                              tiles, anchorWorldPos, viewFloor, cameraPos,
                              viewportPos, viewportSize, zoom, style, animTicks,
                              animateCreatures);
  return true;
}

} // namespace MapEditor::Rendering
