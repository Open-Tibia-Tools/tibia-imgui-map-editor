#include "Rendering/Frame/FrameDataCollector.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Rendering/Passes/SpawnTintPass.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/ChunkVisibilityManager.h"
#include "Services/ViewSettings.h"
#include <algorithm>


namespace MapEditor {
namespace Rendering {

void FrameDataCollector::beginFrame() {
  missing_sprites_.clear();
  // Note: chunk_buffer_ is cleared by collectSpawns when needed
}

void FrameDataCollector::collectSpawns(const Domain::ChunkedMap &map,
                                       int floor_z, const VisibleBounds &bounds,
                                       OverlayCollector &collector,
                                       const Services::ViewSettings &settings) {
  SpawnTintPass::collectVisibleSpawns(map, floor_z, bounds, collector, settings,
                                      chunk_buffer_);
}

void FrameDataCollector::endFrame(Services::SpriteManager *sprites) {
  if (sprites && !missing_sprites_.empty()) {
    std::sort(missing_sprites_.begin(), missing_sprites_.end());
    missing_sprites_.erase(
        std::unique(missing_sprites_.begin(), missing_sprites_.end()),
        missing_sprites_.end());
    sprites->requestSpritesAsync(missing_sprites_);
  }
}

} // namespace Rendering
} // namespace MapEditor
