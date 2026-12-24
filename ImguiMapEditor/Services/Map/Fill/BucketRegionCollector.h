#pragma once

#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
class GroundBrush;
class IBrush;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
}

namespace Services {
class BrushSettingsService;
class ClientDataService;
} // namespace Services

namespace Services::Map::Fill {

enum class BucketVisualKind : uint8_t {
  NormalFill = 0,
  BorderSwap = 1,
  EraseFill = 2
};

enum class BucketGuardMatch : uint8_t {
  None = 0,
  GroundPatch = 1,
  BorderOnly = 2,
  RoomFloorSameGround = 3,
  RoomFloorAnyGround = 4,
  WallBrush = 5,
  WallAny = 6,
  SurfaceBrush = 7,
  EraserGround = 8,
  EraserItem = 9,
};

/**
 * Compact 1-bit-per-tile planar bitset with sparse fallback and retained
 * allocation across viewport updates.
 */
class BucketPlanarBitset {
public:
  void reset(const Domain::ViewportTileBounds &bounds);
  void clear() noexcept;

  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }
  [[nodiscard]] size_t count() const noexcept { return count_; }
  [[nodiscard]] bool contains(int32_t x, int32_t y) const noexcept;
  bool insert(int32_t x, int32_t y);
  [[nodiscard]] bool hasNeighbor8(int32_t x, int32_t y) const noexcept;

private:
  static constexpr uint64_t kFlatAreaLimit = 2'097'152ull; // 256 KB max
  [[nodiscard]] static uint64_t packXY(int32_t x, int32_t y) noexcept {
    return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) |
           static_cast<uint32_t>(y);
  }

  int32_t min_x_ = 0;
  int32_t min_y_ = 0;
  size_t width_ = 0;
  size_t height_ = 0;
  size_t active_words_ = 0;
  size_t count_ = 0;
  bool use_flat_ = false;
  std::vector<uint64_t> flat_;
  std::unordered_set<uint64_t> sparse_;
};

struct BucketRegionInput {
  const Domain::ChunkedMap *map = nullptr;
  const Brushes::BrushRegistry *registry = nullptr;
  const Services::BrushSettingsService *brush_settings = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  const Brushes::IBrush *brush = nullptr;
  Domain::Position cursor_pos{};
  Domain::ViewportTileBounds viewport_bounds{};
  bool ignore_room_walls = false;
  bool erase_mode = false;
  uint16_t hovered_item_id = 0;
  std::span<const Domain::Position> selection_mask;
};

struct BucketRegionResult {
  bool valid = false;
  bool outside_selection_mask = false;
  bool selection_masked = false;
  bool viewport_clipped = false;
  bool is_ground_like = false;
  bool has_synthetic_void_tiles = false;
  bool erase_mode = false;
  bool super_erase = false;
  bool border_only_swap = false;
  bool constrained_to_room = false;
  BucketGuardMatch guard_match = BucketGuardMatch::None;
  BucketVisualKind visual_kind = BucketVisualKind::NormalFill;
  uint32_t badge_accent_argb = 0xFF4AE8D8u;
  std::string badge_text;
  const Brushes::GroundBrush *source_ground_brush = nullptr;
  const Brushes::IBrush *source_surface_brush = nullptr;
  uint16_t raw_ground_id = 0;
  uint32_t source_match_item_id = 0;
  bool source_match_ground = false;
  Domain::ViewportTileBounds clamped_bounds{};
  BucketPlanarBitset target_bitset;
  std::vector<Domain::Position> tiles;
  std::vector<Domain::Position> synthetic_solid_tiles;
  std::vector<Domain::Selection::EntityId> target_entities;
  size_t total_matched_count = 0;

  void reset() noexcept;
};

/**
 * Pure zero-GL, zero-ImGui, zero-TileDiff viewport-bounded region collector
 * for Ctrl+D Bucket Fill previews.
 */
struct BucketRegionCollector {
  [[nodiscard]] static bool collect(const BucketRegionInput &in,
                                    BucketRegionResult &out);
};

} // namespace Services::Map::Fill
} // namespace MapEditor
