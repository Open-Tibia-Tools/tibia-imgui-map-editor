#pragma once

#include "Application/Selection/PreviewSilhouetteBuilder.h"
#include "Application/Selection/TilePartCollector.h"
#include "Application/Selection/UnifiedSilhouetteMask.h"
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
class PreviewTileOverrideProvider;
} // namespace Preview
} // namespace Services

namespace AppLogic {

struct WysiwygPreviewSilhouetteRequest {
  const Domain::ChunkedMap *map = nullptr;
  const Services::Preview::PreviewTileOverrideProvider *preview_overrides =
      nullptr;
  const Domain::ITileOverrideProvider *effective_overrides = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::ViewSettings *view_settings = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  int16_t active_floor = Config::Map::GROUND_LAYER;
  float zoom = 1.0f;
  int64_t anim_item_ms = 0;
  int64_t anim_creature_ms = 0;
  uint64_t map_mutation_epoch = 0;
  bool extract_cpu_segments = false;
};

struct WysiwygPreviewSilhouetteResult {
  bool active = false;
  bool has_primary = false;
  bool has_alert = false;
  PreviewAlertKind alert_kind = PreviewAlertKind::None;
  bool had_missing_masks = false;
  bool has_animated_targets = false;
  UnifiedSilhouetteResult primary; // Slot 3a (unified Gold: Primary + AutoBorderDelta)
  UnifiedSilhouetteResult alert;   // Slot 3c (Red: Doomed / Erase / Invalid)

  void reset() noexcept {
    active = false;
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
 * Reusable hoisted cache and scratch buffers for zero-allocation multi-floor
 * WYSIWYG preview silhouettes across 60 FPS cursor moves and pulsing frames.
 */
struct WysiwygPreviewSilhouetteCache {
  struct EnvKey {
    const Domain::ChunkedMap *map = nullptr;
    const Services::Preview::PreviewTileOverrideProvider *preview_overrides =
        nullptr;
    const Domain::ITileOverrideProvider *effective_overrides = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    uint64_t preview_revision = 0;
    uint64_t effective_overrides_revision = 0;
    uint64_t map_mutation_epoch = 0;
    uint64_t sprite_cache_generation = 0;
    size_t alpha_mask_count = 0;
    int16_t active_floor = Config::Map::GROUND_LAYER;
    bool show_all_floors = true;
    Core::FloorVisibilityMode vis_mode =
        Core::FloorVisibilityMode::ClientVisible;
    bool show_creatures = true;
    bool animate_items = true;
    bool animate_creatures = true;
    bool zoom_allows_anim = true;
    bool lod_active = false;
    int mask_step = 1;
    int zoom_q = 0;
    bool extract_cpu_segments = false;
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
  std::vector<Domain::Position> primary_seeds;
  std::vector<Domain::Position> alert_seeds;
  std::vector<Domain::Position> primary_synthetic;
  std::vector<Domain::Position> alert_synthetic;
  std::vector<uint32_t> predecode_ids;
  std::vector<uint8_t> primary_groups;
  std::vector<uint8_t> alert_groups;
  WysiwygPreviewSilhouetteResult result;

  void clear() noexcept;
};

/**
 * Pure-CPU, headless CTest-safe multi-floor silhouette builder for Modern
 * WYSIWYG previews driven by PreviewTileOverrideProvider + UnifiedSilhouetteMask.
 *
 * Produces up to 2 synchronized, z-1/SE-occluded merged union masks using pure
 * 2.5D depth priority (unified Primary Gold -> Alert Red).
 */
struct WysiwygPreviewSilhouetteBuilder {
  static constexpr size_t kMaxSyncPredecodeSprites =
      PreviewSilhouetteBuilder::kMaxSyncPredecodeSprites;
  static constexpr int kMaxMaskDim =
      PreviewSilhouetteBuilder::kMaxPreviewMaskDim;
  static constexpr size_t kMaxMaskPixels =
      PreviewSilhouetteBuilder::kMaxPreviewMaskPixels;
  static constexpr int kCarpetHoleCloseRadiusPx = 5;

  static void build(const WysiwygPreviewSilhouetteRequest &req,
                    WysiwygPreviewSilhouetteResult &out,
                    WysiwygPreviewSilhouetteCache *scratch_host = nullptr);

  [[nodiscard]] static const WysiwygPreviewSilhouetteResult &
  updateCached(const WysiwygPreviewSilhouetteRequest &req,
               WysiwygPreviewSilhouetteCache &cache);
};

} // namespace AppLogic
} // namespace MapEditor
