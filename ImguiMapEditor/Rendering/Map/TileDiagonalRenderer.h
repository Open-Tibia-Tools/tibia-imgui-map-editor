#pragma once

#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ITileOverrideProvider.h"
#include "Rendering/Tile/ItemRenderer.h"
#include "Rendering/Tile/TileColor.h"
#include "Rendering/Tile/TileIndicatorEmitter.h"
#include "Services/ViewSettings.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor {

namespace Domain {
class Tile;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace Rendering {

struct AnimationTicks;
class CreatureRenderer;
class GroundRenderer;
class ISelectionDataProvider;
struct OverlayCollector;
class SpriteEmitter;

/**
 * Cached selection AABB bounds for O(1) per-tile selection short-circuiting.
 */
struct TileSelectionBounds {
  const ISelectionDataProvider *provider = nullptr;
  int32_t min_x = 0;
  int32_t min_y = 0;
  int32_t max_x = 0;
  int32_t max_y = 0;
  int16_t min_z = 0;
  int16_t max_z = 0;
  bool has_selection = false;

  [[nodiscard]] constexpr bool contains(int x, int y, int z) const noexcept {
    return provider != nullptr && has_selection && x >= min_x && x <= max_x &&
           y >= min_y && y <= max_y && z >= min_z && z <= max_z;
  }
};

/**
 * Dedicated collaborator for 4-stage per-diagonal tile/creature occlusion
 * ordering across chunks.
 *
 * Owns reusable per-diagonal scratch buffers so hot-path chunk traversal
 * performs zero steady-state allocations while keeping cached MDI chunk builds
 * and dynamic immediate rendering pixel-identical.
 */
class TileDiagonalRenderer {
public:
  struct Slot {
    const Domain::Tile *tile = nullptr;
    int tile_x = 0;
    int tile_y = 0;
    float screen_x = 0.0f;
    float screen_y = 0.0f;
    TileColor ground_color{1.0f, 1.0f, 1.0f};
    float item_alpha = 1.0f;
    float elevation = 0.0f;
    TileRenderMeta meta{};
    Domain::TileOverrideView override_view{};
    bool is_overridden = false;
    bool in_selection_bounds = false;
    bool hook_south = false;
    bool hook_east = false;
    bool check_tooltips = false;
    bool tile_needs_tooltip = false;
    bool defer_common_after_creatures = false;
    size_t bottom_begin = 0;
    size_t bottom_count = 0;
    size_t common_begin = 0;
    size_t common_count = 0;
    size_t on_top_begin = 0;
    size_t on_top_count = 0;
  };

  struct DiagonalCollectParams {
    const Domain::Chunk *chunk = nullptr;
    int32_t chunk_wx = 0;
    int32_t chunk_wy = 0;
    int floor_z = 0;
    float chunk_screen_x = 0.0f;
    float chunk_screen_y = 0.0f;
    float zoom = 1.0f;
    int diagonal = 0;
    const Domain::ITileOverrideProvider *override_provider = nullptr;
  };

  struct RenderContext {
    SpriteEmitter &emitter;
    Services::SpriteManager &sprite_manager;
    const Services::ClientDataService *client_data = nullptr;
    const Services::ViewSettings *view_settings = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    ItemRenderer &item_renderer;
    GroundRenderer &ground_renderer;
    CreatureRenderer &creature_renderer;
    TileSelectionBounds selection{};
    int floor_z = 0;
    float zoom = 1.0f;
    float alpha = 1.0f;
    bool is_lod_active = false;
    float current_zoom = 1.0f;
    const AnimationTicks &anim_ticks;
    std::vector<uint32_t> &missing_sprites;
    OverlayCollector *overlay_collector = nullptr;
    std::vector<const Domain::Tile *> *tooltip_tiles = nullptr;
  };

  /**
   * Collects active tiles along one chunk diagonal (lx + ly = diagonal),
   * resolving any overrides.
   * @return true if at least one collected tile contains a creature.
   */
  [[nodiscard]] bool collectDiagonal(const DiagonalCollectParams &params);

  [[nodiscard]] bool empty() const noexcept { return slots_.empty(); }
  [[nodiscard]] std::span<const Slot> slots() const noexcept { return slots_; }

  /**
   * Renders the collected creature-bearing diagonal in 4 stages:
   * - Stage A: ground + AlwaysOnBottom items (order 1 before != 1)
   * - Stage B: non-deferred common items
   * - Stage C: creatures
   * - Stage D: deferred blocking multi-tile common stacks + OnTop + tooltips
   */
  void renderCreatureDiagonal(const RenderContext &ctx);

  /**
   * Walks all diagonals of a chunk (with optional tile overrides), delegating
   * creatureless diagonals to `queue_single_tile` and creature-bearing
   * diagonals to the 4-stage occlusion pass.
   */
  template <typename QueueTileFn>
  void queueChunkDiagonals(
      const RenderContext &ctx, const Domain::Chunk *chunk, int32_t chunk_wx,
      int32_t chunk_wy, float chunk_screen_x, float chunk_screen_y,
      const Domain::ITileOverrideProvider *override_provider,
      QueueTileFn &&queue_single_tile) {
    DiagonalCollectParams collect_params{
        .chunk = chunk,
        .chunk_wx = chunk_wx,
        .chunk_wy = chunk_wy,
        .floor_z = ctx.floor_z,
        .chunk_screen_x = chunk_screen_x,
        .chunk_screen_y = chunk_screen_y,
        .zoom = ctx.zoom,
        .diagonal = 0,
        .override_provider = override_provider,
    };

    constexpr int kSize = Domain::Chunk::SIZE;
    constexpr int kNumDiagonals = kSize + kSize - 1;
    for (int diagonal = 0; diagonal < kNumDiagonals; ++diagonal) {
      collect_params.diagonal = diagonal;
      const bool diag_has_creature = collectDiagonal(collect_params);
      if (slots_.empty()) {
        continue;
      }
      if (!diag_has_creature) {
        for (const Slot &slot : slots_) {
          queue_single_tile(*slot.tile, slot.tile_x, slot.tile_y, slot.screen_x,
                            slot.screen_y,
                            slot.is_overridden ? &slot.override_view : nullptr);
        }
        continue;
      }
      renderCreatureDiagonal(ctx);
    }
  }

  /**
   * Renders a chunk (or virtual void chunk when `chunk == nullptr`) with tile
   * overrides, routing to the 4-stage diagonal pass whenever creatures exist
   * in either the base chunk or the override layer.
   */
  template <typename QueueTileFn>
  void queueOverriddenChunk(
      const RenderContext &ctx, const Domain::Chunk *chunk, int32_t chunk_wx,
      int32_t chunk_wy, float chunk_screen_x, float chunk_screen_y,
      const Domain::ITileOverrideProvider &override_provider,
      QueueTileFn &&queue_single_tile) {
    const auto floor_i16 = static_cast<int16_t>(ctx.floor_z);
    const bool has_creatures =
        ctx.view_settings && ctx.view_settings->show_creatures &&
        !ctx.view_settings->show_as_minimap &&
        ((chunk && chunk->getCreatureCount() > 0) ||
         override_provider.hasCreatureOverridesInChunk(
             chunk_wx >> 5, chunk_wy >> 5, floor_i16));
    if (has_creatures) {
      queueChunkDiagonals(ctx, chunk, chunk_wx, chunk_wy, chunk_screen_x,
                          chunk_screen_y, &override_provider,
                          queue_single_tile);
      return;
    }

    constexpr int kSize = Domain::Chunk::SIZE;
    constexpr int kNumDiagonals = kSize + kSize - 1;
    const float size = Config::Rendering::TILE_SIZE * ctx.zoom;
    for (int diagonal = 0; diagonal < kNumDiagonals; ++diagonal) {
      const int advance = (diagonal >= kSize) ? (diagonal - kSize + 1) : 0;
      for (int ly = diagonal - advance, lx = advance; ly >= 0 && lx < kSize;
           --ly, ++lx) {
        const int tx = chunk_wx + lx;
        const int ty = chunk_wy + ly;
        const Domain::TileOverrideView ov =
            override_provider.resolveOverride(tx, ty, floor_i16);
        if (ov.kind == Domain::TileOverrideKind::Delete) {
          continue;
        }
        const float sx = chunk_screen_x + static_cast<float>(lx) * size;
        const float sy = chunk_screen_y + static_cast<float>(ly) * size;
        if (ov.kind == Domain::TileOverrideKind::Replace) {
          if (!ov.tile) {
            continue;
          }
          queue_single_tile(*ov.tile, tx, ty, sx, sy, &ov);
        } else {
          const Domain::Tile *base_tile =
              chunk ? chunk->getTileUnsafe(lx, ly) : nullptr;
          if (!base_tile) {
            continue;
          }
          queue_single_tile(*base_tile, tx, ty, sx, sy, nullptr);
        }
      }
    }
  }

private:
  void prepareSlots(const RenderContext &ctx, float base_item_alpha);
  void classifySlotItems(Slot &slot, const RenderContext &ctx);
  void emitStageA(const RenderContext &ctx, float size,
                  bool animate_creatures);
  void emitStageB(const RenderContext &ctx, float size,
                  bool animate_creatures);
  void emitStageC(const RenderContext &ctx, float size,
                  bool animate_creatures);
  void emitStageD(const RenderContext &ctx, float size,
                  bool animate_creatures);
  void emitSlotCommonItems(Slot &slot, const RenderContext &ctx, float size,
                           const ItemRenderer::ItemRenderParams &render_params);

  std::vector<Slot> slots_;
  std::vector<ItemRenderer::RenderItem> bottom_cache_;
  std::vector<ItemRenderer::RenderItem> common_cache_;
  std::vector<ItemRenderer::RenderItem> on_top_cache_;
};

} // namespace Rendering
} // namespace MapEditor
