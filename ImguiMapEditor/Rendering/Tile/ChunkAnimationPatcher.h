#pragma once

#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Tile/ChunkSpriteCache.h"
#include <cstdint>
#include <vector>

namespace MapEditor::Services {
class SpriteManager;
}

namespace MapEditor::Rendering {

// Updates animated item and creature sprite IDs in-place inside a cached chunk.
// Returns true on success; returns false when a Protobuf frame dimension change
// or outfit frame-group switch requires a one-time chunk re-bake.
bool updateChunkAnimatedPatches(ChunkSpriteCache &cache,
                                ChunkSpriteCache::CachedChunk *cached,
                                Services::SpriteManager &sprite_manager,
                                const AnimationTicks &anim_ticks,
                                bool patch_items, bool patch_creatures,
                                std::vector<uint32_t> &missing_sprites);

} // namespace MapEditor::Rendering
