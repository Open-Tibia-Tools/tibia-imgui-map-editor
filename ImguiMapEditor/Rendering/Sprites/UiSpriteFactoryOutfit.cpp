#include "UiSpriteFactory.h"
#include "UiSpriteFactoryInternal.h"
#include "Core/OutfitColors.h"
#include "Utils/ImageBlending.h"
#include "Utils/SpriteUtils.h"
#include <algorithm>
#include <vector>

namespace MapEditor::Services {

namespace {

using UiSpriteDetail::compositeGridParts;
using UiSpriteDetail::DecodedGridPart;

void fnvMix(uint64_t &hash, uint64_t value) noexcept {
  for (int i = 0; i < 8; ++i) {
    hash ^= (value >> (i * 8)) & 0xFFULL;
    hash *= 1099511628211ULL;
  }
}

uint32_t makeColorHash(uint8_t head, uint8_t body, uint8_t legs,
                       uint8_t feet) noexcept {
  return (static_cast<uint32_t>(head) << 24) |
         (static_cast<uint32_t>(body) << 16) |
         (static_cast<uint32_t>(legs) << 8) | static_cast<uint32_t>(feet);
}

bool shouldReverseAddons(const IO::DatItemFragment &data, int dir) noexcept {
  switch (dir & 3) {
  case 0:
    return data.reverse_addons_north;
  case 1:
    return data.reverse_addons_east;
  case 2:
    return data.reverse_addons_south;
  case 3:
    return data.reverse_addons_west;
  }
  return false;
}

void gatherOutfitDrawParts(IO::ISpriteSource *src,
                           const IO::DatItemFragment &data,
                           const std::vector<uint32_t> &sprites,
                           bool use_walking, const Domain::Outfit &outfit,
                           uint8_t head, uint8_t body, uint8_t legs,
                           uint8_t feet, int dir, int z_pattern, int frame,
                           std::vector<DecodedGridPart> &out_parts,
                           std::vector<int> &col_widths,
                           std::vector<int> &row_heights) {
  const int w = std::max<int>(1, use_walking ? data.walk_width : data.width);
  const int h = std::max<int>(1, use_walking ? data.walk_height : data.height);
  const int layers =
      std::max<int>(1, use_walking ? data.walk_layers : data.layers);
  const int pat_x =
      std::max<int>(1, use_walking ? data.walk_pattern_x : data.pattern_x);
  const int pat_y =
      std::max<int>(1, use_walking ? data.walk_pattern_y : data.pattern_y);
  const int safe_dir = ((dir % pat_x) + pat_x) % pat_x;

  col_widths.assign(static_cast<size_t>(w), 32);
  row_heights.assign(static_cast<size_t>(h), 32);

  std::vector<int> y_order;
  y_order.reserve(static_cast<size_t>(pat_y));
  y_order.push_back(0);
  for (int yp = 1; yp < pat_y; ++yp) {
    if (yp - 1 < 31 && (outfit.lookAddons & (1u << (yp - 1)))) {
      y_order.push_back(yp);
    }
  }
  if (y_order.size() > 2 && shouldReverseAddons(data, safe_dir)) {
    std::reverse(y_order.begin() + 1, y_order.end());
  }

  for (int yp : y_order) {
    for (int cy = 0; cy < h; ++cy) {
      for (int cx = 0; cx < w; ++cx) {
        const uint32_t base_idx = Utils::SpriteUtils::getOutfitSpriteIndex(
            &data, use_walking, cx, cy, 0, safe_dir, yp, z_pattern, frame);
        if (base_idx >= sprites.size() || sprites[base_idx] == 0) {
          continue;
        }
        auto base =
            Utils::SpriteUtils::loadDecodedSprite(src, sprites[base_idx]);
        if (!base || !base->valid()) {
          continue;
        }
        if (layers >= 2) {
          const uint32_t tmpl_idx = Utils::SpriteUtils::getOutfitSpriteIndex(
              &data, use_walking, cx, cy, 1, safe_dir, yp, z_pattern, frame);
          if (tmpl_idx < sprites.size() && sprites[tmpl_idx] != 0 &&
              sprites[tmpl_idx] != sprites[base_idx]) {
            auto tmpl =
                Utils::SpriteUtils::loadDecodedSprite(src, sprites[tmpl_idx]);
            const size_t px_count =
                static_cast<size_t>(base->width) * base->height;
            if (tmpl && tmpl->valid() &&
                tmpl->rgba_data.size() >= px_count * 4) {
              Domain::Outfit co;
              co.lookHead = head;
              co.lookBody = body;
              co.lookLegs = legs;
              co.lookFeet = feet;
              Rendering::OutfitColorizer::colorize(base->rgba_data.data(),
                                                   tmpl->rgba_data.data(),
                                                   px_count, co);
            }
          }
        }
        if (!UiSpriteFactory::hasVisiblePixels(*base)) {
          continue;
        }
        col_widths[static_cast<size_t>(cx)] = std::max(
            col_widths[static_cast<size_t>(cx)], static_cast<int>(base->width));
        row_heights[static_cast<size_t>(cy)] = std::max(
            row_heights[static_cast<size_t>(cy)], static_cast<int>(base->height));
        out_parts.push_back(DecodedGridPart{cx, cy, std::move(*base)});
      }
    }
  }
}

} // namespace

uint64_t UiSpriteFactory::makeOutfitKey(uint32_t outfit_id,
                                        const Domain::Outfit &outfit, int dir,
                                        int body_frame, int mount_frame,
                                        bool body_walking, bool mount_walking,
                                        uint32_t mount_id) noexcept {
  uint64_t h = 14695981039346656037ULL;
  fnvMix(h, outfit_id);
  fnvMix(h, makeColorHash(static_cast<uint8_t>(outfit.lookHead),
                          static_cast<uint8_t>(outfit.lookBody),
                          static_cast<uint8_t>(outfit.lookLegs),
                          static_cast<uint8_t>(outfit.lookFeet)));
  fnvMix(h, outfit.lookAddons);
  fnvMix(h, mount_id);
  fnvMix(h, makeColorHash(static_cast<uint8_t>(outfit.lookMountHead),
                          static_cast<uint8_t>(outfit.lookMountBody),
                          static_cast<uint8_t>(outfit.lookMountLegs),
                          static_cast<uint8_t>(outfit.lookMountFeet)));
  fnvMix(h, static_cast<uint64_t>(dir & 0xF) |
                (body_walking ? 0x10ULL : 0ULL) |
                (mount_walking ? 0x20ULL : 0ULL));
  const uint64_t packed_frames =
      static_cast<uint64_t>((body_frame & 0x7F) | ((mount_frame & 0x7F) << 7));
  return (1ULL << 63) | (packed_frames << 48) | (h & 0x0000FFFFFFFFFFFFULL);
}

SpriteFrame UiSpriteFactory::composeOutfitFrame(
    IO::ISpriteSource *src, const IO::DatItemFragment *outfit_data,
    const Domain::Outfit &outfit, int dir, int body_frame, bool body_walking,
    const IO::DatItemFragment *mount_data, int mount_frame,
    bool mount_walking) {
  if (!src || !outfit_data) {
    return {};
  }

  const bool use_body_walk = body_walking && outfit_data->has_frame_groups &&
                             !outfit_data->walk_sprite_ids.empty();
  const auto &body_sprites =
      use_body_walk ? outfit_data->walk_sprite_ids
                    : (outfit_data->has_frame_groups &&
                               !outfit_data->idle_sprite_ids.empty()
                           ? outfit_data->idle_sprite_ids
                           : outfit_data->sprite_ids);
  if (body_sprites.empty()) {
    return {};
  }

  const bool has_mount =
      (mount_data != nullptr && outfit_data->pattern_z > 1 &&
       !mount_data->sprite_ids.empty());
  const int body_z = has_mount ? 1 : 0;

  std::vector<DecodedGridPart> body_parts;
  std::vector<int> body_cw, body_rh;
  gatherOutfitDrawParts(
      src, *outfit_data, body_sprites, use_body_walk, outfit,
      static_cast<uint8_t>(outfit.lookHead),
      static_cast<uint8_t>(outfit.lookBody),
      static_cast<uint8_t>(outfit.lookLegs),
      static_cast<uint8_t>(outfit.lookFeet), dir, body_z, body_frame,
      body_parts, body_cw, body_rh);

  if (body_parts.empty() && !has_mount) {
    return {};
  }

  std::vector<bool> body_occ(body_cw.size() * body_rh.size(), true);
  const auto body_bounds =
      computeOccupiedGridBounds(body_cw, body_rh, body_occ);
  SpriteFrame body_frame_img =
      compositeGridParts(body_parts, body_cw, body_rh, body_bounds);
  if (!has_mount) {
    return body_frame_img;
  }

  const bool use_mount_walk = mount_walking && mount_data->has_frame_groups &&
                              !mount_data->walk_sprite_ids.empty();
  const auto &mount_sprites =
      use_mount_walk ? mount_data->walk_sprite_ids
                     : (mount_data->has_frame_groups &&
                                !mount_data->idle_sprite_ids.empty()
                            ? mount_data->idle_sprite_ids
                            : mount_data->sprite_ids);
  std::vector<DecodedGridPart> mount_parts;
  std::vector<int> mount_cw, mount_rh;
  Domain::Outfit mo;
  gatherOutfitDrawParts(
      src, *mount_data, mount_sprites, use_mount_walk, mo,
      static_cast<uint8_t>(outfit.lookMountHead),
      static_cast<uint8_t>(outfit.lookMountBody),
      static_cast<uint8_t>(outfit.lookMountLegs),
      static_cast<uint8_t>(outfit.lookMountFeet), dir, 0, mount_frame,
      mount_parts, mount_cw, mount_rh);
  std::vector<bool> mount_occ(mount_cw.size() * mount_rh.size(), true);
  SpriteFrame mount_img = compositeGridParts(
      mount_parts, mount_cw, mount_rh,
      computeOccupiedGridBounds(mount_cw, mount_rh, mount_occ));

  if (mount_img.empty()) {
    return body_frame_img;
  }
  if (body_frame_img.empty()) {
    return mount_img;
  }

  const int mx = mount_data->has_offset ? static_cast<int>(mount_data->offset_x) : 0;
  const int my = mount_data->has_offset ? static_cast<int>(mount_data->offset_y) : 0;
  const int bw = body_frame_img.width;
  const int bh = body_frame_img.height;
  const int mw = mount_img.width;
  const int mh = mount_img.height;
  const int min_x = std::min(-bw, -mx - mw);
  const int max_x = std::max(0, -mx);
  const int min_y = std::min(-bh, -my - mh);
  const int max_y = std::max(0, -my);
  const int out_w = max_x - min_x;
  const int out_h = max_y - min_y;
  if (out_w <= 0 || out_h <= 0) {
    return {};
  }
  SpriteFrame combined;
  combined.width = out_w;
  combined.height = out_h;
  combined.rgba.assign(static_cast<size_t>(out_w) * out_h * 4u, 0);
  Utils::ImageBlending::blendSpriteTile(
      mount_img.rgba.data(), mw, mh, combined.rgba.data(), out_w,
      -mx - mw - min_x, -my - mh - min_y, out_h);
  Utils::ImageBlending::blendSpriteTile(
      body_frame_img.rgba.data(), bw, bh, combined.rgba.data(), out_w,
      -bw - min_x, -bh - min_y, out_h);
  return combined;
}

Rendering::Texture *UiSpriteFactory::getOutfitTexture(
    const IO::DatItemFragment *outfit_data, const Domain::Outfit &outfit,
    int dir, int body_frame, bool body_walking,
    const IO::DatItemFragment *mount_data, int mount_frame,
    bool mount_walking) {
  if (!sprite_source_ || !outfit_data) {
    return nullptr;
  }
  const uint32_t mount_id = mount_data ? mount_data->id : 0u;
  const uint64_t key = makeOutfitKey(outfit_data->id, outfit, dir, body_frame,
                                     mount_frame, body_walking, mount_walking,
                                     mount_id);
  if (auto it = texture_cache_.find(key); it != texture_cache_.end()) {
    tex_lru_order_.splice(tex_lru_order_.begin(), tex_lru_order_,
                          it->second.lru_it);
    return it->second.texture.get();
  }
  const SpriteFrame *cached = frame_cache_.find(key);
  const SpriteFrame &composed =
      cached ? *cached
             : frame_cache_.insert(
                   key, composeOutfitFrame(sprite_source_.get(), outfit_data,
                                           outfit, dir, body_frame,
                                           body_walking, mount_data,
                                           mount_frame, mount_walking));
  return getOrUploadTexture(key, composed, body_frame > 0 || mount_frame > 0);
}

} // namespace MapEditor::Services
