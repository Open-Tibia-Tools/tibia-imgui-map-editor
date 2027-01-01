#pragma once

#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Tile/ChunkSpriteCache.h"
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Services {
class SpriteManager;
}

namespace MapEditor::Rendering {

// Partitions raw baked AnimatedPatch entries into deduplicated synchronized
// item groups (evaluated once per unique ItemType / variant per chunk) and
// per-tile asynchronous patches. Safe to call on worker threads.
void compileAnimatedPatches(std::span<const AnimatedPatch> raw_patches,
                            int64_t baked_global_ms, bool has_pending_sprites,
                            CompiledAnimatedPatches &out);

// Updates animated item and creature sprite IDs (and 1x1 variable-dimension
// rects) in-place inside a cached chunk. Returns true on success; returns
// false when a multi-cell frame dimension change or outfit frame-group switch
// requires a one-time chunk re-bake.
bool updateChunkAnimatedPatches(ChunkSpriteCache &cache,
                                ChunkSpriteCache::CachedChunk *cached,
                                Services::SpriteManager &sprite_manager,
                                const AnimationTicks &anim_ticks,
                                bool patch_items, bool patch_creatures,
                                std::vector<uint32_t> &missing_sprites);

} // namespace MapEditor::Rendering
