#pragma once

#include "Core/TextureHandle.h"
#include "Core/TileIndicatorTypes.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/OutfitOverlay.h"
#include "Presentation/Overlays/PreviewOverlayTypes.h"
#include "Rendering/Overlays/OverlayAtlasBatch.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include "Services/Preview/PreviewOcclusionCollector.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <deque>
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
class GpuDevice;
class GpuFrameContext;
class GpuPipelineCache;
class GpuStagingRing;
class OverlaySpriteCache;
} // namespace MapEditor::Rendering

namespace MapEditor::Presentation {

/**
 * GPU atlas-instanced preview renderer collaborating with PreviewOverlay.
 *
 * Owns the OverlayAtlasBatch instance buffer, deferred creature/indicator
 * lists, ImDrawList callback payloads, atlas cache invalidation keys, and
 * painter-ordered resolved sprite parts for silhouette rendering.
 */
class PreviewOverlayAtlasRenderer {
public:
  struct RenderContext {
    ImDrawList *drawList = nullptr;
    const Services::ClientDataService *clientData = nullptr;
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
    bool modernHighlight = false;
    bool recordResolvedParts = false;
    uint64_t previewRevision = 0;
    uint64_t providerId = 0;
    bool entriesRebuilt = false;
    Rendering::GpuFrameContext *gpuFrameContext = nullptr;
  };

  PreviewOverlayAtlasRenderer() = default;

  [[nodiscard]] bool initialize(Rendering::GpuDevice &device,
                                Rendering::GpuPipelineCache &pipelines,
                                Rendering::GpuStagingRing *staging_ring = nullptr);
  void shutdown() noexcept;

  void invalidateCache() noexcept { atlas_cache_valid_ = false; }

  [[nodiscard]] bool tryRender(const RenderContext &ctx);

  [[nodiscard]] const PreviewResolvedPartsSnapshot &
  getResolvedParts() const noexcept {
    return resolved_parts_;
  }
  [[nodiscard]] uint64_t getResolvedPartsRevision() const noexcept {
    return resolved_parts_revision_;
  }
  [[nodiscard]] bool hasCachedResolvedParts() const noexcept {
    return atlas_cache_valid_ && cached_recorded_parts_;
  }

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
    const Rendering::GpuFrameContext *frame_ctx = nullptr;
    const Rendering::AtlasManager *atlas_manager = nullptr;
    glm::vec2 anchor_screen_px{0.0f};
    glm::vec2 vp_pos{0.0f};
    glm::vec2 vp_size{0.0f};
    float zoom = 1.0f;
    size_t first_instance = 0;
    size_t instance_count = 0;
  };

  struct EmitItemToAtlasOptions {
    const Services::Preview::PreviewItemData *item = nullptr;
    Domain::Position worldPos{};
    glm::vec2 tileBasePx{0.0f};
    glm::vec4 tint{1.0f};
    bool applyElevation = true;
    bool clipToCovered = false;
    bool previewHookSouth = false;
    bool previewHookEast = false;
    bool replaceMapHooks = false;
    const Domain::ItemType *preResolvedType = nullptr;
    bool recordParts = false;
    bool isOccluder = false;
    bool isInvalid = false;
    bool isErasePreview = false;
    bool isPrimaryFootprint = true;
  };

  static void atlasBatchCallback(const ImDrawList *parent,
                                 const ImDrawCmd *cmd);

  void emitItemToAtlas(const RenderContext &ctx,
                       const EmitItemToAtlasOptions &opts, float &accumElev,
                       const Rendering::SpriteDimensionsResolver &dims,
                       bool &outPending,
                       Core::TileIndicatorType &outIndicator);

  void emitOccluderEntry(const RenderContext &ctx,
                         const PreviewRenderEntry &entry,
                         const glm::vec2 &tileBasePx,
                         const Rendering::SpriteDimensionsResolver &dims,
                         bool recordParts, bool &pending);

  void emitPreviewTileEntry(const RenderContext &ctx,
                            const PreviewRenderEntry &entry,
                            const Services::Preview::PreviewTileData &tile,
                            const glm::vec2 &tileBasePx, ImU32 baseTintU,
                            const Rendering::SpriteDimensionsResolver &dims,
                            bool recordParts, bool &pending);

  struct RebuildInstancesKey {
    uint32_t mapRev = 0;
    uint64_t atlasVer = 0;
    uint64_t sprGen = 0;
    size_t sprCount = 0;
    int64_t itemAnimBucket = 0;
    int64_t creatureAnimBucket = 0;
    bool lodActive = false;
    bool animZoomActive = false;
    bool recordParts = false;
  };

  void rebuildInstances(const RenderContext &ctx,
                        const RebuildInstancesKey &key);

  void renderDeferredOverlays(const RenderContext &ctx);

  Rendering::OutfitOverlay outfit_renderer_;
  Rendering::OverlayAtlasBatch atlas_batch_;
  std::vector<const Domain::ItemType *> tile_item_types_scratch_;
  std::vector<Rendering::SpritePartRect> item_parts_scratch_;
  std::vector<Rendering::SpriteInstance> atlas_instances_;
  PreviewResolvedPartsSnapshot resolved_parts_;
  std::vector<DeferredIndicator> deferred_indicators_;
  std::vector<DeferredCreature> deferred_creatures_;
  std::deque<CallbackPayload> cb_payloads_;
  int cb_payload_frame_ = -1;

  bool atlas_cache_valid_ = false;
  bool atlas_has_pending_sprites_ = false;
  bool atlas_has_clipped_occluders_ = false;
  bool atlas_has_animated_items_ = false;
  bool atlas_has_animated_creatures_ = false;
  bool cached_modern_highlight_ = false;
  bool cached_recorded_parts_ = false;
  bool cached_lod_active_ = false;
  bool cached_anim_zoom_active_ = false;
  float cached_clip_eps_world_px_ = 0.0f;
  uint64_t cached_preview_rev_ = 0;
  uint64_t cached_provider_id_ = 0;
  uint32_t cached_map_rev_ = 0;
  uint64_t cached_atlas_ver_ = 0;
  uint64_t cached_sprite_gen_ = 0;
  size_t cached_sprite_count_ = 0;
  int64_t cached_anim_bucket_ = -1;
  int64_t cached_creature_anim_bucket_ = -1;
  int cached_floor_ = -1;
  Domain::Position cached_anchor_{0, 0, 0};
  Services::Preview::PreviewStyle cached_style_ =
      Services::Preview::PreviewStyle::Ghost;
  uint64_t resolved_parts_revision_ = 0;
};

} // namespace MapEditor::Presentation
