#include "Services/Visual/SpriteUtils.h"
#include <algorithm>

namespace MapEditor::Services::Visual {

uint32_t SpriteUtils::getSpriteIndex(int width, int height, int layers,
                                     int pattern_x_count, int pattern_y_count,
                                     int pattern_z_count, int frame_count,
                                     int w, int h, int layer, int pattern_x,
                                     int pattern_y, int pattern_z, int frame) {
  const int safe_w = std::max<int>(1, width);
  const int safe_h = std::max<int>(1, height);
  const int safe_l = std::max<int>(1, layers);
  const int safe_px = std::max<int>(1, pattern_x_count);
  const int safe_py = std::max<int>(1, pattern_y_count);
  const int safe_pz = std::max<int>(1, pattern_z_count);
  const int safe_f = std::max<int>(1, frame_count);

  int safe_frame = frame % safe_f;
  if (safe_frame < 0) {
    safe_frame += safe_f;
  }

  uint32_t index = static_cast<uint32_t>(safe_frame);
  index = index * static_cast<uint32_t>(safe_pz) +
          static_cast<uint32_t>(std::clamp(pattern_z, 0, safe_pz - 1));
  index = index * static_cast<uint32_t>(safe_py) +
          static_cast<uint32_t>(std::clamp(pattern_y, 0, safe_py - 1));
  index = index * static_cast<uint32_t>(safe_px) +
          static_cast<uint32_t>(std::clamp(pattern_x, 0, safe_px - 1));
  index = index * static_cast<uint32_t>(safe_l) +
          static_cast<uint32_t>(std::clamp(layer, 0, safe_l - 1));
  index = index * static_cast<uint32_t>(safe_h) +
          static_cast<uint32_t>(std::clamp(h, 0, safe_h - 1));
  index = index * static_cast<uint32_t>(safe_w) +
          static_cast<uint32_t>(std::clamp(w, 0, safe_w - 1));
  return index;
}

uint32_t SpriteUtils::getOutfitSpriteIndex(const IO::ClientItem *item,
                                           bool use_walking_group, int w, int h,
                                           int layer, int pattern_x,
                                           int pattern_y, int pattern_z,
                                           int frame) {
  if (!item) {
    return 0;
  }
  if (use_walking_group && item->has_frame_groups &&
      !item->walk_sprite_ids.empty()) {
    return getSpriteIndex(item->walk_width, item->walk_height,
                          item->walk_layers, item->walk_pattern_x,
                          item->walk_pattern_y, item->walk_pattern_z,
                          item->walk_frames, w, h, layer, pattern_x, pattern_y,
                          pattern_z, frame);
  }
  const int idle_frames =
      item->has_frame_groups ? item->idle_frames : item->frames;
  return getSpriteIndex(item->width, item->height, item->layers,
                        item->pattern_x, item->pattern_y, item->pattern_z,
                        idle_frames, w, h, layer, pattern_x, pattern_y,
                        pattern_z, frame);
}

uint32_t SpriteUtils::getSpriteIndex(const IO::ClientItem *item, int w, int h,
                                     int layer, int pattern_x, int pattern_y,
                                     int pattern_z, int frame) {
  if (!item)
    return 0;
  return getSpriteIndex(item->width, item->height, item->layers,
                        item->pattern_x, item->pattern_y, item->pattern_z,
                        item->frames, w, h, layer, pattern_x, pattern_y,
                        pattern_z, frame);
}

uint32_t SpriteUtils::getSpriteIndex(const Domain::ItemType *item, int w,
                                     int h, int layer, int pattern_x,
                                     int pattern_y, int pattern_z, int frame) {
  if (!item)
    return 0;
  return getSpriteIndex(item->width, item->height, item->layers,
                        item->pattern_x, item->pattern_y, item->pattern_z,
                        item->frames, w, h, layer, pattern_x, pattern_y,
                        pattern_z, frame);
}

std::optional<IO::DecodedSprite>
SpriteUtils::loadDecodedSprite(IO::ISpriteSource *sprite_source,
                               uint32_t sprite_id) {
  if (!sprite_source || sprite_id == 0) {
    return std::nullopt;
  }

  auto decoded = sprite_source->loadDecodedSprite(sprite_id);
  if (!decoded || !decoded->valid()) {
    return std::nullopt;
  }

  return decoded;
}

std::vector<uint8_t>
SpriteUtils::loadDecodedSprite(const std::shared_ptr<IO::SprReader> &spr_reader,
                               uint32_t sprite_id) {
  auto decoded = loadDecodedSprite(spr_reader.get(), sprite_id);
  if (!decoded) {
    return {};
  }
  return std::move(decoded->rgba_data);
}

} // namespace MapEditor::Services::Visual
