#pragma once

#include "Core/Config.h"
#include "Core/FlatHashMap.h"
#include "Core/RenderLodPolicy.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Preview/PreviewTypes.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Services::Preview {

/**
 * Per-tile semantic role metadata aligned 1:1 with the virtual Domain::Tile
 * produced by PreviewTileOverrideProvider. Enables O(1) stack_index
 * classification in PreviewSilhouetteBuilder / UnifiedSilhouetteMask without
 * leaking Preview concepts into Domain/ or Rendering/.
 */
struct OverrideTileRoles {
  PreviewItemRole ground_role = PreviewItemRole::ContextExisting;
  PreviewItemRole creature_role = PreviewItemRole::ContextExisting;
  bool has_ground_override = false;
  bool has_creature_override = false;
  std::vector<PreviewItemRole> item_roles; // 1:1 aligned with tile->getItems()
  bool is_primary_footprint = false;
  bool is_invalid = false;
  bool is_erase_preview = false;
  bool is_deleted = false;
  bool has_primary_target = false;
  bool has_autoborder_target = false;
  bool has_alert_target = false;
  bool use_closed_outer_silhouette = false;
};

/**
 * Non-destructive virtual tile override provider for Modern WYSIWYG brush,
 * autoborder, erase, creature, paste, and drag previews.
 *
 * Translates PreviewTileData into virtual Domain::Tile snapshots (preserving
 * untouched map ground, items, attributes, and creatures) and serves BOTH:
 * - TerrainPass / TileRenderer via Domain::ITileOverrideProvider (single-lookup
 *   TileOverrideView with per-slot translucency, underlay ground, and delete).
 * - PreviewSilhouetteBuilder / UnifiedSilhouetteMask via findTileRoles() and
 *   getOverridePositions() for multi-floor-occluded Primary/AutoBorder/Alert
 *   silhouettes.
 *
 * Enforces hybrid WYSIWYG caps (kMaxWysiwygTiles / kMaxWysiwygChunks) and
 * returns false from rebuild() for huge Paste/Drag or pure metadata brushes so
 * PreviewOverlay cleanly handles them without bypassing chunk VBOs.
 */
class PreviewTileOverrideProvider final : public Domain::ITileOverrideProvider {
public:
  static constexpr size_t kMaxWysiwygTiles =
      Core::RenderLodPolicy::kMaxWysiwygTiles;
  static constexpr size_t kMaxWysiwygChunks =
      Core::RenderLodPolicy::kMaxWysiwygChunks;
  static constexpr float kModernTranslucentAlpha = 0.78f;

  PreviewTileOverrideProvider() = default;

  /**
   * Rebuilds virtual tiles from `tiles` anchored at `anchor` against `map`.
   * O(1) cache hit when (preview_revision != 0, provider_id, anchor,
   * map_revision, translucent_mode, wysiwyg_zoom_ok, tiles.size(), &map) are
   * unchanged.
   *
   * @return true when WYSIWYG overrides are active (isActive() == true);
   *         false when below kWysiwygMinTilePx, empty, pure metadata-only, or
   *         exceeding hybrid caps.
   */
  bool rebuild(const Domain::ChunkedMap &map,
               const ClientDataService *client_data,
               const std::vector<PreviewTileData> &tiles,
               const Domain::Position &anchor, bool translucent_mode,
               uint64_t preview_revision, uint64_t provider_id,
               uint64_t map_revision, float zoom = 1.0f);

  void clear() noexcept;

  // Domain::ITileOverrideProvider
  [[nodiscard]] bool hasOverridesInChunk(int32_t chunk_x, int32_t chunk_y,
                                         int16_t floor_z) const noexcept override;

  [[nodiscard]] const Domain::Tile *
  findOverrideTile(int32_t x, int32_t y, int16_t z) const noexcept override;

  [[nodiscard]] Domain::TileOverrideView
  resolveOverride(int32_t x, int32_t y, int16_t z) const noexcept override;

  void collectOverrideChunks(
      int32_t min_cx, int32_t min_cy, int32_t max_cx, int32_t max_cy,
      int16_t floor_z,
      std::vector<std::pair<int32_t, int32_t>> &out_chunks) const override;

  [[nodiscard]] bool
  hasCreatureOverridesInChunk(int32_t chunk_x, int32_t chunk_y,
                              int16_t floor_z) const noexcept override;

  [[nodiscard]] uint64_t getOverrideRevision() const noexcept override {
    return revision_;
  }

  void collectOverridePositionsInChunk(
      int32_t chunk_x, int32_t chunk_y, int16_t floor_z,
      std::vector<Domain::Position> &out_positions) const override;

  // Metadata queries for PreviewSilhouetteBuilder / UnifiedSilhouetteMask
  [[nodiscard]] const OverrideTileRoles *
  findTileRoles(const Domain::Position &pos) const noexcept;

  [[nodiscard]] std::span<const Domain::Position>
  getOverridePositions() const noexcept {
    return positions_;
  }

  [[nodiscard]] bool isActive() const noexcept { return active_; }
  [[nodiscard]] bool hasAnyPrimary() const noexcept { return has_any_primary_; }
  [[nodiscard]] bool hasAnyAutoborder() const noexcept {
    return has_any_autoborder_;
  }
  [[nodiscard]] bool hasAnyAlert() const noexcept { return has_any_alert_; }
  [[nodiscard]] uint64_t getRevision() const noexcept { return revision_; }
  [[nodiscard]] size_t tileCount() const noexcept { return entries_.size(); }
  [[nodiscard]] size_t chunkCount() const noexcept { return chunk_keys_.size(); }

private:
  struct Entry {
    Domain::Position pos{};
    Domain::Tile tile;
    OverrideTileRoles roles;
    Domain::TileOverrideView view{};
    std::unique_ptr<Domain::Item> underlay_ground;
  };

  void clearEntriesOnly() noexcept;
  void bumpRevision() noexcept;
  [[nodiscard]] bool passesHybridCaps(const std::vector<PreviewTileData> &tiles,
                                      const Domain::Position &anchor,
                                      float zoom, size_t &out_payload_count);
  void buildVirtualEntries(const Domain::ChunkedMap &map,
                           const ClientDataService *client_data,
                           const std::vector<PreviewTileData> &tiles,
                           const Domain::Position &anchor,
                           size_t payload_tile_count);
  void finalizeViewsAndIndices(const Domain::ChunkedMap &map,
                               bool translucent_mode);

  static constexpr size_t kFloorCount =
      static_cast<size_t>(Config::Map::MAX_FLOOR - Config::Map::MIN_FLOOR + 1);

  std::vector<Entry> entries_;
  std::vector<Domain::Position> positions_;
  Core::FlatHashMap<uint64_t, size_t> pos_to_index_;
  Core::FlatHashSet<uint64_t> chunk_keys_;
  Core::FlatHashMap<uint64_t, std::vector<Domain::Position>> chunk_positions_;
  Core::FlatHashSet<uint64_t> creature_chunk_keys_;
  std::array<std::vector<std::pair<int32_t, int32_t>>, kFloorCount>
      floor_chunks_;

  bool valid_ = false;
  bool active_ = false;
  bool has_any_primary_ = false;
  bool has_any_autoborder_ = false;
  bool has_any_alert_ = false;
  uint64_t revision_ = 0u;

  const Domain::ChunkedMap *cached_map_ptr_ = nullptr;
  uint64_t cached_preview_revision_ = 0u;
  uint64_t cached_provider_id_ = 0u;
  Domain::Position cached_anchor_{};
  uint64_t cached_map_revision_ = 0u;
  size_t cached_tile_count_ = 0u;
  bool cached_translucent_mode_ = false;
  bool cached_wysiwyg_zoom_ok_ = true;
};

} // namespace MapEditor::Services::Preview
