#pragma once

#include "Core/TileIndicatorTypes.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/OutfitOverlay.h"
#include "Presentation/Overlays/PreviewMultiCellLayout.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Rendering/Overlays/OverlayAtlasBatch.h"
#include "Services/Preview/PreviewOcclusionCollector.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <glm/glm.hpp>
#include <imgui.h>
#include <span>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace MapEditor::Services

namespace MapEditor::Rendering {
struct AnimationTicks;
class AtlasManager;
class OverlaySpriteCache;
} // namespace MapEditor::Rendering

namespace MapEditor::Presentation {

/**
 * GPU atlas-instanced preview renderer collaborating with PreviewOverlay.
 *
 * Owns the OverlayAtlasBatch instance buffer, deferred creature/indicator
 * lists, ImDrawList callback payloads, atlas cache invalidation keys, and
 * reusable multi-cell scratch buffers.
 */
class PreviewOverlayAtlasRenderer {
public:
  struct RenderContext {
    ImDrawList *drawList = nullptr;
    Services::ClientDataService *clientData = nullptr;
    Services::SpriteManager *spriteManager = nullptr;
    Rendering::OverlaySpriteCache *spriteCache = nullptr;
    const Services::TechnicalItemRegistry *technicalItems = nullptr;
    std::span<const Services::Preview::PreviewTileData> tiles;
    std::span<const PreviewRenderEntry> renderEntries;
    const Services::Preview::PreviewOcclusionScratch *occlusionScratch = nullptr;
    Domain::Position anchorWorldPos{};
    int viewFloor = 7;
    glm::vec2 cameraPos{0.0f};
    glm::vec2 viewportPos{0.0f};
    glm::vec2 viewportSize{0.0f};
    float zoom = 1.0f;
    Services::Preview::PreviewStyle style =
        Services::Preview::PreviewStyle::Ghost;
    const Domain::ChunkedMap *map = nullptr;
    const Rendering::AnimationTicks *animTicks = nullptr;
    bool animateItems = false;
    bool animateCreatures = false;
    uint64_t previewRevision = 0;
    uint64_t providerId = 0;
    bool entriesRebuilt = false;
  };

  PreviewOverlayAtlasRenderer() = default;

  void setShaderDirectory(std::filesystem::path shader_directory);
  void invalidateCache() noexcept { atlas_cache_valid_ = false; }

  [[nodiscard]] bool tryRender(const RenderContext &ctx);

private:
  struct DeferredIndicator {
    Domain::Position worldPos{};
    Core::TileIndicatorType type = Core::TileIndicatorType::None;
    bool isInvalid = false;
  };

  struct DeferredCreature {
    Domain::Position worldPos{};
    size_t tileIndex = 0;
    size_t instanceIndex = 0;
    float elevationPx = 0.0f;
  };

  struct CallbackPayload {
    Rendering::OverlayAtlasBatch *batch = nullptr;
    const Rendering::AtlasManager *atlas = nullptr;
    glm::vec2 anchor_screen_px{0.0f};
    glm::vec2 vp_pos{0.0f};
    glm::vec2 vp_size{0.0f};
    float zoom = 1.0f;
    size_t first_instance = 0;
    size_t instance_count = 0;
  };

  static void atlasBatchCallback(const ImDrawList *parent,
                                 const ImDrawCmd *cmd);

  void emitItemToAtlas(const RenderContext &ctx,
                       const Services::Preview::PreviewItemData &item,
                       const Domain::Position &worldPos,
                       const glm::vec2 &tileBasePx, float &accumElev,
                       const glm::vec4 &tint, bool applyElev,
                       bool clipToCovered, const Domain::ItemType *preType,
                       bool &outPending, Core::TileIndicatorType &outIndicator,
                       const PreviewItemPatternLayout &layout);

  void emitOccluderEntry(const RenderContext &ctx,
                         const PreviewRenderEntry &entry,
                         const glm::vec2 &tileBasePx, bool &pending);

  void emitPreviewTileEntry(const RenderContext &ctx,
                            const PreviewRenderEntry &entry,
                            const Services::Preview::PreviewTileData &tile,
                            const glm::vec2 &tileBasePx, ImU32 baseTintU,
                            bool &pending);

  void rebuildInstances(const RenderContext &ctx, uint32_t mapRev,
                        uint64_t atlasVer, uint64_t sprGen, size_t sprCount,
                        int64_t animBucket);

  void renderDeferredOverlays(const RenderContext &ctx);

  Rendering::OutfitOverlay outfit_renderer_;
  Rendering::OverlayAtlasBatch atlas_batch_;
  PreviewMultiCellScratch<const Rendering::AtlasRegion *> multi_cell_scratch_;
  std::vector<Rendering::SpriteInstance> atlas_instances_;
  std::vector<DeferredIndicator> deferred_indicators_;
  std::vector<DeferredCreature> deferred_creatures_;
  std::deque<CallbackPayload> cb_payloads_;
  int cb_payload_frame_ = -1;

  bool atlas_cache_valid_ = false;
  bool atlas_has_pending_sprites_ = false;
  bool atlas_has_clipped_occluders_ = false;
  float cached_clip_eps_world_px_ = 0.0f;
  uint64_t cached_preview_rev_ = 0;
  uint64_t cached_provider_id_ = 0;
  uint32_t cached_map_rev_ = 0;
  uint64_t cached_atlas_ver_ = 0;
  uint64_t cached_sprite_gen_ = 0;
  size_t cached_sprite_count_ = 0;
  int64_t cached_anim_bucket_ = -1;
  int cached_floor_ = -1;
  Domain::Position cached_anchor_{0, 0, 0};
  Services::Preview::PreviewStyle cached_style_ =
      Services::Preview::PreviewStyle::Ghost;
};

} // namespace MapEditor::Presentation
