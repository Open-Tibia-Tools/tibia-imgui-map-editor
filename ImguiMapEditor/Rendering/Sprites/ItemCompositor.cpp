#include "ItemCompositor.h"
#include "IO/ISpriteSource.h"
#include "IO/SprReader.h"
#include "Utils/ImageBlending.h"
#include "Utils/SpriteUtils.h"
#include <algorithm>
#include <numeric>
#include <vector>

namespace MapEditor {
namespace Services {

ItemCompositor::ItemCompositor(
    std::shared_ptr<IO::ISpriteSource> sprite_source)
    : sprite_source_(std::move(sprite_source)) {}

ItemCompositor::ItemCompositor(std::shared_ptr<IO::SprReader> spr_reader)
    : ItemCompositor(
          std::static_pointer_cast<IO::ISpriteSource>(std::move(spr_reader))) {
}

Rendering::Texture *
ItemCompositor::getCompositedItemTexture(const Domain::ItemType *type) {
  if (!type || type->sprite_ids.empty() || !sprite_source_) {
    return nullptr;
  }

  const uint32_t client_id = type->client_id;

  auto it = cache_.find(client_id);
  if (it != cache_.end()) {
    return it->second.get();
  }

  // Single-tile single-layer: load directly
  if (type->width == 1 && type->height == 1 && type->layers <= 1 &&
      !type->sprite_ids.empty()) {
    const uint32_t sprite_id = type->sprite_ids[0];
    auto decoded =
        Utils::SpriteUtils::loadDecodedSprite(sprite_source_.get(), sprite_id);
    if (!decoded || !decoded->valid()) {
      return nullptr;
    }
    auto texture = std::make_unique<Rendering::Texture>(
        decoded->width, decoded->height, decoded->rgba_data.data());
    Rendering::Texture *ptr = texture.get();
    cache_[client_id] = std::move(texture);
    return ptr;
  }

  // Multi-tile or multi-layer: composite all parts with variable dimensions
  const int w = std::max<int>(1, type->width);
  const int h = std::max<int>(1, type->height);
  const int layers = std::max<int>(1, type->layers);

  struct DecodedPart {
    int cx = 0;
    int cy = 0;
    IO::DecodedSprite spr;
  };

  std::vector<DecodedPart> parts;
  parts.reserve(static_cast<size_t>(w) * h * layers);
  std::vector<int> col_widths(static_cast<size_t>(w), 32);
  std::vector<int> row_heights(static_cast<size_t>(h), 32);

  // Iterate layers, then tile grid (matches map renderer order)
  for (int layer = 0; layer < layers; ++layer) {
    for (int cy = 0; cy < h; ++cy) {
      for (int cx = 0; cx < w; ++cx) {
        const size_t sprite_index = Utils::SpriteUtils::getSpriteIndex(
            type, cx, cy, layer, 0, 0, 0, 0);
        if (sprite_index >= type->sprite_ids.size()) {
          continue;
        }

        const uint32_t sprite_id = type->sprite_ids[sprite_index];
        auto decoded = Utils::SpriteUtils::loadDecodedSprite(
            sprite_source_.get(), sprite_id);
        if (!decoded || !decoded->valid()) {
          continue;
        }

        col_widths[static_cast<size_t>(cx)] = std::max(
            col_widths[static_cast<size_t>(cx)], static_cast<int>(decoded->width));
        row_heights[static_cast<size_t>(cy)] = std::max(
            row_heights[static_cast<size_t>(cy)], static_cast<int>(decoded->height));
        parts.push_back(DecodedPart{cx, cy, std::move(*decoded)});
      }
    }
  }

  const int total_w = std::accumulate(col_widths.begin(), col_widths.end(), 0);
  const int total_h = std::accumulate(row_heights.begin(), row_heights.end(), 0);
  if (total_w <= 0 || total_h <= 0) {
    return nullptr;
  }

  std::vector<int> col_offsets(static_cast<size_t>(w), 0);
  int accum_x = total_w;
  for (int cx = 0; cx < w; ++cx) {
    accum_x -= col_widths[static_cast<size_t>(cx)];
    col_offsets[static_cast<size_t>(cx)] = accum_x;
  }

  std::vector<int> row_offsets(static_cast<size_t>(h), 0);
  int accum_y = total_h;
  for (int cy = 0; cy < h; ++cy) {
    accum_y -= row_heights[static_cast<size_t>(cy)];
    row_offsets[static_cast<size_t>(cy)] = accum_y;
  }

  std::vector<uint8_t> composite_rgba(
      static_cast<size_t>(total_w) * static_cast<size_t>(total_h) * 4, 0);

  for (const auto &part : parts) {
    const int dest_x = col_offsets[static_cast<size_t>(part.cx)] +
                       (col_widths[static_cast<size_t>(part.cx)] -
                        static_cast<int>(part.spr.width));
    const int dest_y = row_offsets[static_cast<size_t>(part.cy)] +
                       (row_heights[static_cast<size_t>(part.cy)] -
                        static_cast<int>(part.spr.height));

    Utils::ImageBlending::blendSpriteTile(
        part.spr.rgba_data.data(), part.spr.width, part.spr.height,
        composite_rgba.data(), total_w, dest_x, dest_y, total_h);
  }

  auto texture = std::make_unique<Rendering::Texture>(total_w, total_h,
                                                      composite_rgba.data());
  Rendering::Texture *ptr = texture.get();
  cache_[client_id] = std::move(texture);

  return ptr;
}

void ItemCompositor::clearCache() { cache_.clear(); }

} // namespace Services
} // namespace MapEditor
