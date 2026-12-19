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
};

} // namespace MapEditor::Rendering
