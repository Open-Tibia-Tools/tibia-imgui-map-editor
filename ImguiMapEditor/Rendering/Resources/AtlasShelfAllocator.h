#pragma once

#include "Core/Config.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor {
namespace Rendering {

/**
 * Pure CPU shelf/grid slot allocator for TextureAtlas layers.
 *
 * Separates 32x32 (1x1 cell) sprites into dedicated Uniform1x1 layers
 * (O(1) bump cursor + LIFO free list, 100% slot density) and larger/non-square
 * sprites (up to 384x384 / 12x12 cells) into MultiCellShelf layers partitioned
 * by exact (slot_w, slot_h) bucket.
 */
class AtlasShelfAllocator {
public:
  static constexpr int ATLAS_SIZE = Config::Rendering::ATLAS_SIZE;
  static constexpr int BASE_SLOT_SIZE = Config::Rendering::TILE_DIMENSION;
  static constexpr int MAX_SPRITE_CELLS = 12;
  static constexpr int MAX_SPRITE_SIZE = BASE_SLOT_SIZE * MAX_SPRITE_CELLS; // 384
  static constexpr int SLOTS_PER_ROW = ATLAS_SIZE / BASE_SLOT_SIZE;         // 128
  static constexpr int SLOTS_PER_LAYER = SLOTS_PER_ROW * SLOTS_PER_ROW;     // 16384
  static constexpr size_t BUCKET_COUNT =
      static_cast<size_t>(MAX_SPRITE_CELLS) * MAX_SPRITE_CELLS; // 144
  static constexpr size_t BITSET_WORDS_PER_LAYER =
      SLOTS_PER_LAYER / 64; // 256 (2 KB/layer)

  enum class LayerRole : uint8_t { Uniform1x1, MultiCellShelf };

  struct Placement {
    int layer = 0;
    int slot_x = 0;
    int slot_y = 0;
    int slot_w = 1;
    int slot_h = 1;
  };

  AtlasShelfAllocator();

  [[nodiscard]] static bool validateDimensions(int pixel_width, int pixel_height,
                                               int &out_slot_w,
                                               int &out_slot_h) noexcept;

  void reset(int max_layers = Config::Rendering::MAX_ATLAS_LAYERS);

  [[nodiscard]] std::optional<Placement> tryAllocateExisting(int slot_w,
                                                             int slot_h);
  [[nodiscard]] std::optional<int> addLayer(LayerRole role);
  [[nodiscard]] std::optional<Placement> allocateInNewLayer(int layer,
                                                            int slot_w,
                                                            int slot_h);
  bool free(int layer, int slot_x, int slot_y, int slot_w, int slot_h);

  [[nodiscard]] int layerCount() const noexcept {
    return static_cast<int>(layers_.size());
  }

  [[nodiscard]] int activeSprites() const noexcept { return active_sprites_; }

private:
  struct Shelf {
    std::optional<int> layer;
    int shelf_y = 0;
    int next_x = 0;
  };

  struct SizeBucket {
    std::vector<Placement> free_slots;
    std::vector<Shelf> shelves;
  };

  struct LayerState {
    LayerRole role = LayerRole::Uniform1x1;
    int next_1x1_slot = 0;
    int next_free_row = 0;
    std::array<uint64_t, BITSET_WORDS_PER_LAYER> occupancy{};
  };

  static constexpr size_t bucketIndex(int slot_w, int slot_h) noexcept {
    return static_cast<size_t>(slot_w - 1) * MAX_SPRITE_CELLS +
           static_cast<size_t>(slot_h - 1);
  }

  [[nodiscard]] bool isAreaState(int layer, int slot_x, int slot_y, int slot_w,
                                 int slot_h, bool expected_occupied) const noexcept;
  void setAreaOccupied(int layer, int slot_x, int slot_y, int slot_w,
                       int slot_h, bool occupied) noexcept;

  int max_layers_ = Config::Rendering::MAX_ATLAS_LAYERS;
  int active_sprites_ = 0;
  std::optional<int> active_1x1_layer_;
  std::vector<LayerState> layers_;
  std::vector<Placement> free_1x1_slots_;
  std::array<SizeBucket, BUCKET_COUNT> buckets_;
};

} // namespace Rendering
} // namespace MapEditor
