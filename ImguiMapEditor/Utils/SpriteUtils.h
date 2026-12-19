#pragma once
#include "IO/ISpriteSource.h"
#include "IO/Readers/DatReaderBase.h"
#include "IO/SprReader.h"
#include "Domain/ItemType.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace MapEditor {
namespace Utils {

/**
 * Sprite utility functions shared across rendering and services.
 * Provides common sprite index calculation and data loading.
 */
class SpriteUtils {
public:
  static uint32_t getSpriteIndex(int width, int height, int layers,
                                 int pattern_x_count, int pattern_y_count,
                                 int pattern_z_count, int frame_count, int w,
                                 int h, int layer, int pattern_x, int pattern_y,
                                 int pattern_z, int frame);

  /**
   * Calculate sprite index for an outfit's active FrameGroup (idle or walking).
   */
  static uint32_t getOutfitSpriteIndex(const IO::ClientItem *item,
                                       bool use_walking_group, int w, int h,
                                       int layer, int pattern_x, int pattern_y,
                                       int pattern_z, int frame);

  /**
   * Calculate sprite index for given pattern position (ClientItem).
   * RME formula:
   * ((((((frame%frames)*pZ+pZ)*pY+pY)*pX+pX)*layers+layer)*height+h)*width+w
   */
  static uint32_t getSpriteIndex(const IO::ClientItem *item, int w, int h,
                                 int layer, int pattern_x, int pattern_y,
                                 int pattern_z, int frame);

  /**
   * Calculate sprite index for given pattern position (ItemType).
   * Same formula as ClientItem overload.
   */
  static uint32_t getSpriteIndex(const Domain::ItemType *item, int w, int h,
                                 int layer, int pattern_x, int pattern_y,
                                 int pattern_z, int frame);

  /**
   * Load and decode a sprite from an ISpriteSource.
   * Returns decoded sprite with dimensions, or std::nullopt on failure.
   */
  static std::optional<IO::DecodedSprite>
  loadDecodedSprite(IO::ISpriteSource *sprite_source, uint32_t sprite_id);

  /**
   * Load and decode a sprite from SprReader.
   * Returns decoded RGBA data, or empty vector on failure.
   */
  static std::vector<uint8_t>
  loadDecodedSprite(const std::shared_ptr<IO::SprReader> &spr_reader,
                    uint32_t sprite_id);
};

} // namespace Utils
} // namespace MapEditor
