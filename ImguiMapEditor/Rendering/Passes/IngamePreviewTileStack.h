#pragma once

#include "Core/Config.h"
#include "Domain/FormatRules.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Tile/ItemRenderer.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/PreviewItemResolver.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace MapEditor::Rendering {

[[nodiscard]] inline bool
shouldSkipPreviewItem(const Domain::Item *item, const Domain::ItemType *type,
                      const Domain::RenderParityFlags &flags) noexcept {
  if (!item || !type) {
    return true;
  }
  if (flags.skip_zero_client_id && type->client_id == 0u) {
    return true;
  }
  if (!type->isValidForRendering()) {
    return true;
  }
  if (flags.disallow_deprecated_items && type->isDeprecated()) {
    return true;
  }
  return false;
}

template <typename Fn>
inline void
forEachTileItemInOrder(const std::vector<std::unique_ptr<Domain::Item>> &items,
                       bool reverse, Fn &&fn) {
  const size_t n = items.size();
  if (!reverse) {
    for (size_t i = 0; i < n; ++i) {
      if (!fn(items[i].get())) {
        break;
      }
    }
  } else {
    for (size_t i = n; i > 0; --i) {
      if (!fn(items[i - 1].get())) {
        break;
      }
    }
  }
}

[[nodiscard]] inline size_t
effectiveMaxTileThings(const Domain::RenderParityFlags &flags) noexcept {
  return (flags.max_tile_visible_things > 0u)
             ? static_cast<size_t>(flags.max_tile_visible_things)
             : size_t{10u};
}

[[nodiscard]] inline size_t
computeTopItemBudget(const Domain::RenderParityFlags &flags,
                     bool is_player_tile) noexcept {
  const size_t max_things = effectiveMaxTileThings(flags);
  const bool reserve_player = Domain::hasFlag(
      flags.stack_quirks, Domain::StackOrderQuirks::ReserveLocalPlayerSlot);
  return (reserve_player && is_player_tile && max_things > 1u)
             ? (max_things - 1u)
             : max_things;
}

[[nodiscard]] inline bool
shouldClampEmptySplash(const Domain::RenderParityFlags &flags) noexcept {
  return Domain::hasFlag(flags.stack_quirks,
                         Domain::StackOrderQuirks::ClampEmptySplashToWater);
}

struct PreviewTileStackOutput {
  const Domain::Item *ground = nullptr;
  const Domain::ItemType *gtype = nullptr;
  bool tile_ground_is_flat = true;
  bool draw_map_creature = false;
  bool has_blocking_multi = false;
  bool hook_south = false;
  bool hook_east = false;
  float elevation = 0.0f;
};

// Pure, zero-allocation server GetTileDescription stack builder for In-Game
// Preview:
// - Enforces MAX_STACKPOS = 10 (ground -> topItems -> creatures -> top downItems),
//   with Canary's 10th-slot reservation for the local player tile (P0-18).
// - Enforces zero-allocation 2-pass order == 1 before != 1 (P1-03).
// - Supports optional TFS 10.98 LifoEqualTopOrderHint (P1-01).
// - Skips deprecated items (P0-15) and zero-client-id items (P1-28).
// - Always disables wall_hook_fallback (P1-27).
template <typename IsSingleTileFn, typename IsBlockingMultiFn>
[[nodiscard]] inline PreviewTileStackOutput collectPreviewTileStack(
    const Domain::Tile &tile, const Domain::TileOverrideList *tile_overrides,
    const Services::ClientDataService *client_data,
    const Domain::RenderParityFlags &flags, bool show_creatures,
    bool is_player_tile, IsSingleTileFn &&is_single_tile,
    IsBlockingMultiFn &&is_blocking_multi,
    std::vector<ItemRenderer::RenderItem> &bottom_items,
    std::vector<ItemRenderer::RenderItem> &common_items,
    std::vector<ItemRenderer::RenderItem> &on_top_items) {
  constexpr float kMaxElevation = Config::Rendering::MAX_TILE_ELEVATION;

  PreviewTileStackOutput out{};
  const size_t max_things = effectiveMaxTileThings(flags);
  const size_t top_limit = computeTopItemBudget(flags, is_player_tile);
  const bool reserve_player_slot = Domain::hasFlag(
      flags.stack_quirks, Domain::StackOrderQuirks::ReserveLocalPlayerSlot);
  const bool lifo_top = Domain::hasFlag(
      flags.stack_quirks, Domain::StackOrderQuirks::LifoEqualTopOrderHint);

  ResolvedTileHooks hooks;
  const Domain::Item *raw_ground = tile.getGround();
  const Domain::ItemType *raw_gtype =
      Services::GamePreview::resolvePreviewItemType(raw_ground, tile_overrides,
                                                    client_data);
  if (!shouldSkipPreviewItem(raw_ground, raw_gtype, flags)) {
    out.ground = raw_ground;
    out.gtype = raw_gtype;
  }
  out.tile_ground_is_flat =
      (out.ground == nullptr) || (out.gtype != nullptr && is_single_tile(out.gtype));

  // Defense-in-depth: non-ground blocking multi-tile item sitting in ground
  // routes through common_items so it defers after creatures/player.
  const bool ground_is_blocking_multi =
      out.ground && out.gtype && is_blocking_multi(out.gtype);
  const Domain::Item *deferred_ground_item =
      ground_is_blocking_multi ? out.ground : nullptr;
  const Domain::ItemType *deferred_ground_type =
      ground_is_blocking_multi ? out.gtype : nullptr;
  if (ground_is_blocking_multi) {
    out.ground = nullptr;
    out.gtype = nullptr;
    out.tile_ground_is_flat = true;
  }

  size_t thing_count = 0u;
  if (out.ground) {
    ++thing_count;
    hooks.accumulate(out.gtype, out.ground->getServerId(), client_data, false);
  }

  const auto &items = tile.getItems();
  // Pass 1: always_on_top_order == 1 (borders/clips)
  forEachTileItemInOrder(items, lifo_top, [&](const Domain::Item *item) {
    if (thing_count >= top_limit) return false;
    const Domain::ItemType *type =
        Services::GamePreview::resolvePreviewItemType(item, tile_overrides,
                                                      client_data);
    if (shouldSkipPreviewItem(item, type, flags)) return true;
    if (!type->isOnBottom() || type->isOnTop() ||
        type->always_on_top_order != 1) {
      return true;
    }
    ++thing_count;
    hooks.accumulate(type, item->getServerId(), client_data, false);
    if (out.tile_ground_is_flat && is_single_tile(type)) {
      if (type->hasElevation()) {
        out.elevation = std::min(
            kMaxElevation, out.elevation + static_cast<float>(type->elevation));
      }
    } else {
      bottom_items.push_back({item, type});
    }
    return true;
  });

  // Pass 2: always_on_top_order != 1 bottom items (walls)
  forEachTileItemInOrder(items, lifo_top, [&](const Domain::Item *item) {
    if (thing_count >= top_limit) return false;
    const Domain::ItemType *type =
        Services::GamePreview::resolvePreviewItemType(item, tile_overrides,
                                                      client_data);
    if (shouldSkipPreviewItem(item, type, flags)) return true;
    if (!type->isOnBottom() || type->isOnTop() ||
        type->always_on_top_order == 1) {
      return true;
    }
    ++thing_count;
    hooks.accumulate(type, item->getServerId(), client_data, false);
    bottom_items.push_back({item, type});
    return true;
  });

  // Pass 3: OnTop items (order 3)
  forEachTileItemInOrder(items, lifo_top, [&](const Domain::Item *item) {
    if (thing_count >= top_limit) return false;
    const Domain::ItemType *type =
        Services::GamePreview::resolvePreviewItemType(item, tile_overrides,
                                                      client_data);
    if (shouldSkipPreviewItem(item, type, flags)) return true;
    if (!type->isOnTop()) return true;
    ++thing_count;
    hooks.accumulate(type, item->getServerId(), client_data, false);
    on_top_items.push_back({item, type});
    return true;
  });

  // Creatures: Canary reserves the 10th slot for the local player & returns at
  // 10; TFS always sends creatures and only caps downItems at 10.
  const bool has_map_creature = show_creatures && tile.hasCreature();
  if (reserve_player_slot) {
    if (thing_count < max_things) {
      if (is_player_tile) {
        if (thing_count + 1u == max_things) {
          thing_count = max_things;
        } else {
          ++thing_count;
          if (has_map_creature && thing_count < max_things) {
            out.draw_map_creature = true;
            ++thing_count;
          }
        }
      } else if (has_map_creature) {
        out.draw_map_creature = true;
        ++thing_count;
      }
    }
  } else {
    if (has_map_creature) {
      out.draw_map_creature = true;
      ++thing_count;
    }
    if (is_player_tile) {
      ++thing_count;
    }
  }

  // DownItems (common): server sends LIFO from top downward, so keep only the
  // topmost `down_budget` common items in-place (zero allocation).
  const size_t common_begin = common_items.size();
  const size_t down_budget =
      (thing_count < max_things) ? (max_things - thing_count) : 0u;
  if (down_budget > 0u) {
    if (deferred_ground_item) {
      common_items.push_back({deferred_ground_item, deferred_ground_type});
    }
    for (const auto &item_ptr : items) {
      const Domain::Item *item = item_ptr.get();
      const Domain::ItemType *type =
          Services::GamePreview::resolvePreviewItemType(item, tile_overrides,
                                                        client_data);
      if (shouldSkipPreviewItem(item, type, flags)) continue;
      if (type->isOnTop() || type->isOnBottom()) continue;
      common_items.push_back({item, type});
    }
    const size_t total_common = common_items.size() - common_begin;
    if (total_common > down_budget) {
      const size_t drop = total_common - down_budget;
      std::move(
          common_items.begin() + static_cast<std::ptrdiff_t>(common_begin + drop),
          common_items.end(),
          common_items.begin() + static_cast<std::ptrdiff_t>(common_begin));
      common_items.resize(common_begin + down_budget);
    }
  }

  for (size_t i = common_begin; i < common_items.size(); ++i) {
    const auto &entry = common_items[i];
    hooks.accumulate(entry.type, entry.item->getServerId(), client_data, false);
    if (is_blocking_multi(entry.type)) {
      out.has_blocking_multi = true;
    }
  }
  hooks.finalize(false);
  out.hook_south = hooks.hook_south;
  out.hook_east = hooks.hook_east;
  return out;
}

} // namespace MapEditor::Rendering
