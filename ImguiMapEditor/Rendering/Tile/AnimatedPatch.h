#pragma once

#include <cstdint>
#include <vector>

namespace MapEditor::Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
} // namespace MapEditor::Domain

namespace MapEditor::IO {
struct DatItemFragment;
using ClientItem = DatItemFragment;
} // namespace MapEditor::IO

namespace MapEditor::Rendering {

/**
 * Lightweight descriptor for a single animated sprite slot inside a cached
 * chunk's TileInstance range. Allows updating animated frames in-place via
 * targeted 4-byte GPU updates while preserving exact Painter's Algorithm order.
 */
struct AnimatedPatch {
  uint32_t local_instance_index = 0;
  const Domain::ItemType *item_type = nullptr;
  int32_t tile_x = 0;
  int32_t tile_y = 0;
  int16_t tile_z = 0;
  uint16_t pattern_layer_base = 0; // (((pat_z * py + pat_y) * px + pat_x) * layers + layer)
  uint16_t cell_index = 0;         // cy * width + cx
  uint32_t sprite_id_offset = 0;
  uint32_t current_sprite_id = 0;
  uint16_t last_pixel_w = 32;
  uint16_t last_pixel_h = 32;
  float anchor_x = 0.0f;
  float anchor_y = 0.0f;
  bool single_cell_1x1 = false;
};

struct SyncAnimatedInstance {
  uint32_t local_instance_index = 0;
  float anchor_x = 0.0f;
  float anchor_y = 0.0f;
};

struct SyncAnimatedVariantSlot {
  uint16_t pattern_layer_base = 0;
  uint16_t cell_index = 0;
  uint32_t sprite_id_offset = 0;
  uint32_t current_sprite_id = 0;
  uint16_t last_pixel_w = 32;
  uint16_t last_pixel_h = 32;
  bool single_cell_1x1 = false;
  uint32_t first_instance = 0;
  uint32_t instance_count = 0;
};

struct SyncAnimatedItemGroup {
  const Domain::ItemType *item_type = nullptr;
  int32_t last_phase = -1;
  uint32_t first_slot = 0;
  uint32_t slot_count = 0;
};

struct CompiledAnimatedPatches {
  std::vector<SyncAnimatedItemGroup> sync_groups;
  std::vector<SyncAnimatedVariantSlot> sync_slots;
  std::vector<SyncAnimatedInstance> sync_instances;
  std::vector<AnimatedPatch> async_patches;

  [[nodiscard]] bool empty() const noexcept {
    return sync_groups.empty() && async_patches.empty();
  }

  void clear() noexcept {
    sync_groups.clear();
    sync_slots.clear();
    sync_instances.clear();
    async_patches.clear();
  }
};

/**
 * Descriptor for a single idle-animated creature/mount sprite slot inside a
 * cached chunk's TileInstance range. Enables bit-exact idle animation parity
 * with renderDynamic() via 4-byte LUT ID patching without rebuilding chunks.
 */
struct CreatureAnimatedPatch {
  uint32_t local_instance_index = 0;
  const IO::ClientItem *outfit_data = nullptr;
  const std::vector<uint32_t> *sprites = nullptr;
  int frame_count = 1;
  uint16_t cx = 0;
  uint16_t cy = 0;
  uint8_t dir = 0;
  uint8_t y_pattern = 0;
  uint8_t z_pattern = 0;
  uint8_t head = 0;
  uint8_t body = 0;
  uint8_t legs = 0;
  uint8_t feet = 0;
  bool use_walking_group = false;
  uint16_t last_pixel_w = 32;
  uint16_t last_pixel_h = 32;
  uint32_t current_lut_id = 0;
  float se_x = 0.0f;
  float se_y = 0.0f;
  int16_t last_frame = -1;
  bool single_cell_1x1 = false;
};

} // namespace MapEditor::Rendering
