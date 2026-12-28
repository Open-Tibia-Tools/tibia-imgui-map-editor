#pragma once

#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "IO/Loader/SourceFragments.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Services/Preview/PreviewInternalHelpers.h"
#include "Services/Preview/PreviewOcclusionCollector.h"
#include "Services/Preview/PreviewTypes.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
class Item;
struct Outfit;
} // namespace Domain

namespace Rendering {
struct AnimationTicks;
} // namespace Rendering

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace Presentation {

[[nodiscard]] Rendering::SpriteDimensionsResolver
makePreviewDimsResolver(
    const Services::SpriteManager *spriteManager,
    const Services::ClientDataService *clientData) noexcept;

[[nodiscard]] const Domain::ItemType *
resolvePreviewDomainItemType(const Domain::Item *item,
                             const Services::ClientDataService *clientData);

[[nodiscard]] bool isPreviewDrawableOccluderItem(
    const Domain::ItemType *type, const Services::ClientDataService *clientData,
    const Services::TechnicalItemRegistry *techItems);

[[nodiscard]] Services::Preview::PreviewItemData
makePreviewItemFromDomain(const Domain::Item &item) noexcept;

[[nodiscard]] const Domain::Outfit *
resolvePreviewCreatureOutfit(const Services::Preview::PreviewTileData &tile,
                             const Services::ClientDataService *clientData);

[[nodiscard]] bool
isPreviewClientItemAnimated(const IO::ClientItem *data) noexcept;

void resolvePreviewTileItemsAndHooks(
    const Services::Preview::PreviewTileData &tile,
    const Services::ClientDataService *clientData,
    std::vector<const Domain::ItemType *> &outTypes,
    Rendering::ResolvedTileHooks &outHooks);

[[nodiscard]] Rendering::ResolvedTileHooks resolvePreviewHangableHooks(
    const Domain::ItemType &itemType, const Domain::Position &worldPos,
    const Domain::ChunkedMap *map, const Services::ClientDataService *clientData,
    bool previewHookSouth, bool previewHookEast, bool replaceMapHooks);

/**
 * Resolve exact SpritePartRects for a preview item using the shared
 * Rendering::computeItemPartRects geometry engine (0.0 px drift with
 * ItemRenderer, TilePartCollector, and silhouette rasterization).
 */
void computePreviewItemPartRects(
    const Services::Preview::PreviewItemData &item,
    const Domain::ItemType &itemType, const Domain::Position &worldPos,
    const glm::vec2 &originPx, float elevationWorldPx, float scale, float zoom,
    const Domain::ChunkedMap *map, const Services::ClientDataService *clientData,
    const Rendering::AnimationTicks *animTicks, bool animateItems,
    bool previewHookSouth, bool previewHookEast, bool replaceMapHooks,
    const Rendering::SpriteDimensionsResolver &dims,
    std::vector<Rendering::SpritePartRect> &outParts);

/**
 * Resolve exact SpritePartRects for a preview creature (handling outfit,
 * mounts, addons, and lookItem disguises) via Rendering::SpriteGeometry.
 */
[[nodiscard]] bool computePreviewCreaturePartRects(
    const Services::Preview::PreviewTileData &tile,
    const Domain::Position &worldPos, const glm::vec2 &originPx,
    float elevationWorldPx, float scale, float zoom,
    const Domain::ChunkedMap *map,
    const Services::ClientDataService *clientData,
    const Rendering::AnimationTicks *animTicks, bool animateItems,
    bool animateCreatures, const Rendering::SpriteDimensionsResolver &dims,
    std::vector<Rendering::SpritePartRect> &outParts, bool &outIsAnimated);

/**
 * Pure-CPU painter-ordered preview part collector usable both on CPU fallback
 * paths (when PreviewOverlayAtlasRenderer is unavailable) and headless tests.
 */
void collectPreviewResolvedParts(
    std::span<const Services::Preview::PreviewTileData> tiles,
    std::span<const PreviewRenderEntry> renderEntries,
    const Services::Preview::PreviewOcclusionScratch *occlusionScratch,
    const Domain::Position &anchorWorldPos, int viewFloor, float zoom,
    const Domain::ChunkedMap *map,
    const Services::ClientDataService *clientData,
    const Services::TechnicalItemRegistry *technicalItems,
    const Rendering::AnimationTicks *animTicks, bool animateItems,
    bool animateCreatures, const Rendering::SpriteDimensionsResolver &dims,
    std::vector<const Domain::ItemType *> &typeScratch,
    std::vector<Rendering::SpritePartRect> &partScratch,
    PreviewResolvedPartsSnapshot &out);

/**
 * Shared covered-cell clip epsilon in screen pixels for the CPU ImDrawList
 * preview renderer.
 */
[[nodiscard]] constexpr float
computeCoveredCellClipEpsilonScreenPx(float tileSizePx) noexcept {
  return std::min(0.5f, std::max(0.0f, tileSizePx) * 0.1f);
}

/**
 * Shared covered-cell clip epsilon converted to world pixels for the GPU
 * atlas-instanced renderer so (worldEps * zoom == screenEps) identically across
 * all zoom levels.
 */
[[nodiscard]] constexpr float
computeCoveredCellClipEpsilonWorldPx(float tileWorldSizePx,
                                     float zoom) noexcept {
  if (!(zoom > 0.0f)) {
    return 0.0f;
  }
  return computeCoveredCellClipEpsilonScreenPx(tileWorldSizePx * zoom) / zoom;
}

/**
 * Shared covered-cell rectangle clipper for SE occluders used by both the GPU
 * atlas-instanced renderer and the CPU ImDrawList fallback renderer.
 */
template <typename EmitClippedFn>
inline void forEachCoveredCellClip(
    float drawX, float drawY, float w, float h, const glm::vec2 &anchorPx,
    float cellSizePx, float eps, bool roundCellBounds,
    const Domain::Position &worldPos,
    const Services::Preview::PreviewOcclusionScratch &scratch,
    EmitClippedFn &&emitClipped) {
  if (w <= 0.0f || h <= 0.0f || cellSizePx <= 0.0f) {
    return;
  }
  const int32_t txMin =
      worldPos.x +
      static_cast<int32_t>(std::floor((drawX + eps - anchorPx.x) / cellSizePx));
  const int32_t txMax =
      worldPos.x +
      static_cast<int32_t>(
          std::floor((drawX + w - eps - anchorPx.x) / cellSizePx));
  const int32_t tyMin =
      worldPos.y +
      static_cast<int32_t>(std::floor((drawY + eps - anchorPx.y) / cellSizePx));
  const int32_t tyMax =
      worldPos.y +
      static_cast<int32_t>(
          std::floor((drawY + h - eps - anchorPx.y) / cellSizePx));
  if (txMax < txMin || tyMax < tyMin || (txMax - txMin) > 8 ||
      (tyMax - tyMin) > 8) {
    return;
  }

  for (int32_t ty = tyMin; ty <= tyMax; ++ty) {
    for (int32_t tx = txMin; tx <= txMax; ++tx) {
      if (!scratch.isCoveredCellOccludedBy(tx, ty, worldPos.z, worldPos.x,
                                           worldPos.y)) {
        continue;
      }
      float cx0 = anchorPx.x + static_cast<float>(tx - worldPos.x) * cellSizePx;
      float cy0 = anchorPx.y + static_cast<float>(ty - worldPos.y) * cellSizePx;
      float cx1 =
          anchorPx.x + static_cast<float>(tx + 1 - worldPos.x) * cellSizePx;
      float cy1 =
          anchorPx.y + static_cast<float>(ty + 1 - worldPos.y) * cellSizePx;
      if (roundCellBounds) {
        cx0 = std::round(cx0);
        cx1 = std::round(cx1);
        cy0 = std::round(cy0);
        cy1 = std::round(cy1);
      }
      const float rx0 = std::max(drawX, cx0);
      const float rx1 = std::min(drawX + w, cx1);
      const float ry0 = std::max(drawY, cy0);
      const float ry1 = std::min(drawY + h, cy1);
      if (rx1 <= rx0 || ry1 <= ry0) {
        continue;
      }
      emitClipped(rx0, ry0, rx1, ry1, (rx0 - drawX) / w, (ry0 - drawY) / h,
                  (rx1 - drawX) / w, (ry1 - drawY) / h);
    }
  }
}

/**
 * Shared layer-ordered occluder tile traversal: Ground (elev) -> Layers 1..2
 * (elev) -> Layer 3 OnTop (no elev).
 */
template <typename VisitFn>
inline void forEachOccluderTileItem(const Domain::Tile &tile,
                                    const Services::ClientDataService *clientData,
                                    VisitFn &&visit) {
  if (const auto *ground = tile.getGround()) {
    if (const auto *type = resolvePreviewDomainItemType(ground, clientData)) {
      visit(ground, type, true);
    }
  }
  const auto &items = tile.getItems();
  for (int layer = 1; layer <= 2; ++layer) {
    for (const auto &item : items) {
      const auto *type = resolvePreviewDomainItemType(item.get(), clientData);
      if (type && Services::Preview::classifyItemRenderLayer(type) == layer) {
        visit(item.get(), type, true);
      }
    }
  }
  for (const auto &item : items) {
    const auto *type = resolvePreviewDomainItemType(item.get(), clientData);
    if (type && Services::Preview::classifyItemRenderLayer(type) == 3) {
      visit(item.get(), type, false);
    }
  }
}

/**
 * Shared preview tile layer walk: Ground(0) -> OnBottom(1) -> Common(2) ->
 * Creature -> OnTop(3, zero elevation).
 */
template <typename EmitItemFn, typename EmitCreatureFn>
inline void walkPreviewTileLayers(
    const Services::Preview::PreviewTileData &tile,
    std::span<const Domain::ItemType *const> types, EmitItemFn &&emitItem,
    EmitCreatureFn &&emitCreature) {
  const size_t n = types.size();
  for (int layer = 0; layer <= 2; ++layer) {
    for (size_t i = 0; i < n; ++i) {
      if (Services::Preview::classifyItemRenderLayer(types[i]) == layer) {
        emitItem(i, true);
      }
    }
  }
  if (tile.creature_name.has_value()) {
    emitCreature();
  }
  for (size_t i = 0; i < n; ++i) {
    if (Services::Preview::classifyItemRenderLayer(types[i]) == 3) {
      emitItem(i, false);
    }
  }
}

} // namespace Presentation
} // namespace MapEditor
