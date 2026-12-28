#pragma once

#include "Application/Selection/PreviewSilhouetteBuilder.h"
#include "Application/Selection/StrokeAlertTileOverrideProvider.h"
#include "Application/Selection/TilePartCollector.h"
#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Application/Selection/WysiwygPreviewSilhouetteBuilder.h"
#include "Core/Config.h"
#include "Core/FloorVisibilityMode.h"
#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
class ITileOverrideProvider;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
struct ViewSettings;
namespace Preview {
class ActiveStrokeDiffTracker;
struct ActiveStrokeTile;
} // namespace Preview
} // namespace Services

namespace AppLogic {

enum class ActiveStrokeSilhouetteTier : uint8_t {
  None = 0,
  UnclippedSprite = 1,
  ViewportClippedSprite = 2,
  PerimeterAndWashLod = 3,
};

struct ActiveStrokeSilhouetteRequest {
  const Domain::ChunkedMap *map = nullptr;
  const Services::Preview::ActiveStrokeDiffTracker *tracker = nullptr;
  const Domain::ITileOverrideProvider *replace_overrides = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::ViewSettings *view_settings = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  int16_t active_floor = Config::Map::GROUND_LAYER;
  float zoom = 1.0f;
  // Quantized viewport bounds in world pixels relative to tile (0, 0, active_floor).
  bool has_viewport_clip_world_px = false;
  int32_t vp_clip_min_x = 0;
  int32_t vp_clip_min_y = 0;
  int32_t vp_clip_max_x = 0;
  int32_t vp_clip_max_y = 0;
  int64_t anim_item_ms = 0;
  int64_t anim_creature_ms = 0;
  uint64_t map_mutation_epoch = 0;
  bool extract_cpu_segments = false;
};

struct ActiveStrokeSilhouetteResult {
  bool active = false;
  ActiveStrokeSilhouetteTier tier = ActiveStrokeSilhouetteTier::None;
  bool has_primary = false;
  bool has_alert = false;
  PreviewAlertKind alert_kind = PreviewAlertKind::None;
  bool had_missing_masks = false;
  bool has_animated_targets = false;
  UnifiedSilhouetteResult primary; // Slot 3a (unified Gold: Primary + AutoBorderDelta)
  UnifiedSilhouetteResult alert;   // Slot 3c (Red: erased Doomed / deleted-to-void)

  void reset() noexcept {
    active = false;
    tier = ActiveStrokeSilhouetteTier::None;
    has_primary = false;
    has_alert = false;
    alert_kind = PreviewAlertKind::None;
    had_missing_masks = false;
    has_animated_targets = false;
    primary.resetForBuild();
    alert.resetForBuild();
  }
};

/**
 * Hoisted cache & scratch buffers for zero-allocation active brush stroke
 * silhouettes across 60 FPS drag and pulsing frames.
 */
struct ActiveStrokeSilhouetteCache {
  struct EnvKey {
    const Domain::ChunkedMap *map = nullptr;
    const Services::Preview::ActiveStrokeDiffTracker *tracker = nullptr;
    const Domain::ITileOverrideProvider *replace_overrides = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    uint64_t stroke_revision = 0;
    uint64_t replace_overrides_revision = 0;
    uint64_t map_mutation_epoch = 0;
    uint64_t sprite_cache_generation = 0;
    size_t alpha_mask_count = 0;
    int16_t active_floor = Config::Map::GROUND_LAYER;
    bool show_all_floors = true;
    Core::FloorVisibilityMode vis_mode =
        Core::FloorVisibilityMode::ClientVisible;
    bool show_creatures = true;
    bool show_as_minimap = false;
    bool animate_items = true;
    bool animate_creatures = true;
    bool zoom_allows_anim = true;
    bool lod_active = false;
    bool far_zoom_lod = false;
    int mask_step = 1;
    int zoom_q = 0;
    bool extract_cpu_segments = false;
    bool has_clip_key = false;
    int32_t clip_min_x = 0;
    int32_t clip_min_y = 0;
    int32_t clip_max_x = 0;
    int32_t clip_max_y = 0;
    int64_t anim_item_bucket = 0;
    int64_t anim_creature_bucket = 0;

    bool operator==(const EnvKey &) const noexcept = default;
  };

  bool has_key = false;
  bool needs_progressive_predecode = false;
  EnvKey key{};
  uint64_t next_revision = 1;

  TilePartCollector::SearchRangeCache search_range_cache{};
  UnifiedSilhouetteScratch silhouette_scratch;
  StrokeAlertTileOverrideProvider alert_overrides;
  std::vector<Domain::Position> primary_seeds;
  std::vector<Domain::Position> alert_seeds;
  std::vector<Domain::Position> primary_synthetic;
  std::vector<Domain::Position> alert_synthetic;
  std::vector<uint32_t> predecode_ids;
  std::vector<uint8_t> primary_groups;
  std::vector<uint8_t> alert_groups;
  ActiveStrokeSilhouetteResult result;

  void clear() noexcept;
};

/**
 * Pure-CPU, headless CTest-safe 3-tier viewport-clipped silhouette builder for
 * active live-mutating brush strokes driven by ActiveStrokeDiffTracker.
 *
 * - Pass 1 (Primary Gold): reads live ChunkedMap directly (zero Tile cloning,
 *   zero 512-tile cap, full 2.5D + multi-floor occlusion, Wall NE cutout,
 *   Carpet morphological closing).
 * - Pass 2 (Alert Red, Erase strokes): reads silhouette-only
 *   StrokeAlertTileOverrideProvider (never passed to TerrainPass) +
 *   synthetic_solid_tiles for deleted-to-void tiles without sprite geometry.
 */
struct ActiveStrokeSilhouetteBuilder {
  static constexpr int kUnclippedMaxWorldDim = 1024;
  static constexpr size_t kUnclippedMaxTiles = 512u;
  static constexpr size_t kViewportMaxVisibleTiles = 1024u;
  static constexpr int kViewportMaxMaskDim = 1536;
  static constexpr size_t kViewportMaxMaskPixels = 1'200'000u;
  static constexpr float kMinSpriteTilePx =
      PreviewSilhouetteBuilder::kMinSpriteTilePx;
  static constexpr size_t kMaxSyncPredecodeSprites =
      PreviewSilhouetteBuilder::kMaxSyncPredecodeSprites;
  static constexpr int kCarpetHoleCloseRadiusPx =
      WysiwygPreviewSilhouetteBuilder::kCarpetHoleCloseRadiusPx;

  static void build(const ActiveStrokeSilhouetteRequest &req,
                    ActiveStrokeSilhouetteResult &out,
                    ActiveStrokeSilhouetteCache *scratch_host = nullptr);

  [[nodiscard]] static const ActiveStrokeSilhouetteResult &
  updateCached(const ActiveStrokeSilhouetteRequest &req,
               ActiveStrokeSilhouetteCache &cache);
};

} // namespace AppLogic
} // namespace MapEditor
