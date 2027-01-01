#include "UiOutfitSpriteCompositor.h"
#include "Core/OutfitColors.h"
#include "Services/Visual/SpriteUtils.h"
#include "UiSpriteFactory.h"
#include "UiSpriteFactoryInternal.h"
#include "Utils/ImageBlending.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>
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

const std::vector<uint32_t> &
selectDatSprites(const IO::DatItemFragment &data, bool use_walking) noexcept {
  if (use_walking && data.has_frame_groups && !data.walk_sprite_ids.empty()) {
    return data.walk_sprite_ids;
  }
  if (data.has_frame_groups && !data.idle_sprite_ids.empty()) {
    return data.idle_sprite_ids;
  }
  return data.sprite_ids;
}

bool hasAnyDatSprites(const IO::DatItemFragment *data) noexcept {
  if (!data) {
    return false;
  }
  return !data->sprite_ids.empty() || !data->idle_sprite_ids.empty() ||
         !data->walk_sprite_ids.empty();
}

void fillPartSpec(const IO::DatItemFragment &data,
                  const std::vector<uint32_t> &sprites, bool use_walking,
                  uint32_t look_addons, uint8_t head, uint8_t body,
                  uint8_t legs, uint8_t feet, int dir, int z_pattern,
                  int frame, OutfitPartComposeSpec &out_spec) {
  const int w = std::max<int>(1, use_walking ? data.walk_width : data.width);
  const int h = std::max<int>(1, use_walking ? data.walk_height : data.height);
  const int layers =
      std::max<int>(1, use_walking ? data.walk_layers : data.layers);
  const int pat_x =
      std::max<int>(1, use_walking ? data.walk_pattern_x : data.pattern_x);
  const int pat_y =
      std::max<int>(1, use_walking ? data.walk_pattern_y : data.pattern_y);
  const int safe_dir = ((dir % pat_x) + pat_x) % pat_x;

  out_spec.w = static_cast<uint8_t>(std::clamp(w, 1, 255));
  out_spec.h = static_cast<uint8_t>(std::clamp(h, 1, 255));
  out_spec.head = head;
  out_spec.body = body;
  out_spec.legs = legs;
  out_spec.feet = feet;

  std::array<int, 32> stack_y_order{};
  std::vector<int> heap_y_order;
  int *y_order = stack_y_order.data();
  if (pat_y > static_cast<int>(stack_y_order.size())) {
    heap_y_order.assign(static_cast<size_t>(pat_y), 0);
    y_order = heap_y_order.data();
  }
  size_t y_count = 0;
  y_order[y_count++] = 0;
  for (int yp = 1; yp < pat_y; ++yp) {
    if (yp - 1 < 31 && (look_addons & (1u << (yp - 1)))) {
      y_order[y_count++] = yp;
    }
  }
  if (y_count > 2 && shouldReverseAddons(data, safe_dir)) {
    std::reverse(y_order + 1, y_order + y_count);
  }

  for (size_t yi = 0; yi < y_count; ++yi) {
    const int yp = y_order[yi];
    for (int cy = 0; cy < h; ++cy) {
      for (int cx = 0; cx < w; ++cx) {
        const uint32_t base_idx = Visual::SpriteUtils::getOutfitSpriteIndex(
            &data, use_walking, cx, cy, 0, safe_dir, yp, z_pattern, frame);
        if (base_idx >= sprites.size() || sprites[base_idx] == 0u) {
          continue;
        }
        uint32_t tmpl_sprite_id = 0u;
        if (layers >= 2) {
          const uint32_t tmpl_idx = Visual::SpriteUtils::getOutfitSpriteIndex(
              &data, use_walking, cx, cy, 1, safe_dir, yp, z_pattern, frame);
          if (tmpl_idx < sprites.size() && sprites[tmpl_idx] != 0u &&
              sprites[tmpl_idx] != sprites[base_idx]) {
            tmpl_sprite_id = sprites[tmpl_idx];
          }
        }
        out_spec.addCell(OutfitCellSprites{
            .cx = static_cast<uint8_t>(cx),
            .cy = static_cast<uint8_t>(cy),
            .base_sprite_id = sprites[base_idx],
            .template_sprite_id = tmpl_sprite_id,
        });
      }
    }
  }
}

SpriteFrame composePartFromSpec(IO::ISpriteSource *src,
                                const OutfitPartComposeSpec &part) {
  if (!src || part.cell_count == 0u || part.w == 0u || part.h == 0u) {
    return {};
  }

  std::vector<int> col_widths(static_cast<size_t>(part.w), 32);
  std::vector<int> row_heights(static_cast<size_t>(part.h), 32);
  std::vector<DecodedGridPart> parts;
  parts.reserve(part.cell_count);

  for (size_t i = 0; i < part.cell_count; ++i) {
    const OutfitCellSprites &cell = part.cellAt(i);
    if (cell.base_sprite_id == 0u || cell.cx >= part.w || cell.cy >= part.h) {
      continue;
    }
    auto base = Visual::SpriteUtils::loadDecodedSprite(src, cell.base_sprite_id);
    if (!base || !base->valid()) {
      continue;
    }
    if (cell.template_sprite_id != 0u &&
        cell.template_sprite_id != cell.base_sprite_id) {
      auto tmpl =
          Visual::SpriteUtils::loadDecodedSprite(src, cell.template_sprite_id);
      const size_t px_count = static_cast<size_t>(base->width) * base->height;
      if (tmpl && tmpl->valid() && tmpl->rgba_data.size() >= px_count * 4u) {
        Domain::Outfit co;
        co.lookHead = part.head;
        co.lookBody = part.body;
        co.lookLegs = part.legs;
        co.lookFeet = part.feet;
        Rendering::OutfitColorizer::colorize(
            base->rgba_data.data(), tmpl->rgba_data.data(), px_count, co);
      }
    }
    if (!UiSpriteFactory::hasVisiblePixels(*base)) {
      continue;
    }
    col_widths[static_cast<size_t>(cell.cx)] = std::max(
        col_widths[static_cast<size_t>(cell.cx)],
        static_cast<int>(base->width));
    row_heights[static_cast<size_t>(cell.cy)] = std::max(
        row_heights[static_cast<size_t>(cell.cy)],
        static_cast<int>(base->height));
    parts.push_back(DecodedGridPart{static_cast<int>(cell.cx),
                                    static_cast<int>(cell.cy),
                                    std::move(*base)});
  }

  if (parts.empty()) {
    return {};
  }

  std::vector<bool> occ(col_widths.size() * row_heights.size(), true);
  return compositeGridParts(
      parts, col_widths, row_heights,
      UiSpriteFactory::computeOccupiedGridBounds(col_widths, row_heights, occ));
}

} // namespace

bool UiOutfitSpriteCompositor::isMountOnlyRequest(
    const IO::DatItemFragment *outfit_data, const Domain::Outfit &outfit,
    const IO::DatItemFragment *mount_data) noexcept {
  if (outfit_data == nullptr) {
    return mount_data != nullptr;
  }
  return outfit.lookType == 0 && outfit.lookMount != 0 && mount_data != nullptr;
}

uint64_t UiOutfitSpriteCompositor::makeKey(uint32_t outfit_id,
                                           const Domain::Outfit &outfit,
                                           int dir, int body_frame,
                                           int mount_frame, bool body_walking,
                                           bool mount_walking,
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

OutfitComposeSpec UiOutfitSpriteCompositor::buildComposeSpec(
    const IO::DatItemFragment *outfit_data, const Domain::Outfit &outfit,
    int dir, int body_frame, bool body_walking,
    const IO::DatItemFragment *mount_data, int mount_frame,
    bool mount_walking) {
  OutfitComposeSpec spec;

  const auto fillMount = [&](const IO::DatItemFragment &md) {
    const bool use_mount_walk =
        mount_walking && md.has_frame_groups && !md.walk_sprite_ids.empty();
    const auto &mount_sprites = selectDatSprites(md, use_mount_walk);
    if (mount_sprites.empty()) {
      return false;
    }
    fillPartSpec(md, mount_sprites, use_mount_walk, 0u,
                 static_cast<uint8_t>(outfit.lookMountHead),
                 static_cast<uint8_t>(outfit.lookMountBody),
                 static_cast<uint8_t>(outfit.lookMountLegs),
                 static_cast<uint8_t>(outfit.lookMountFeet), dir, 0,
                 mount_frame, spec.mount);
    if (md.has_offset) {
      spec.mount_offset_x = md.offset_x;
      spec.mount_offset_y = md.offset_y;
    }
    return spec.mount.cell_count > 0u;
  };

  if (isMountOnlyRequest(outfit_data, outfit, mount_data)) {
    spec.mount_only = true;
    spec.valid = fillMount(*mount_data);
    return spec;
  }
  if (!outfit_data) {
    return spec;
  }

  const bool use_body_walk = body_walking && outfit_data->has_frame_groups &&
                             !outfit_data->walk_sprite_ids.empty();
  const auto &body_sprites = selectDatSprites(*outfit_data, use_body_walk);
  if (body_sprites.empty()) {
    if (hasAnyDatSprites(mount_data)) {
      spec.mount_only = true;
      spec.valid = fillMount(*mount_data);
    }
    return spec;
  }

  const bool has_mount =
      (mount_data != nullptr && outfit_data->pattern_z > 1 &&
       hasAnyDatSprites(mount_data));
  const int body_z = has_mount ? 1 : 0;

  fillPartSpec(*outfit_data, body_sprites, use_body_walk, outfit.lookAddons,
               static_cast<uint8_t>(outfit.lookHead),
               static_cast<uint8_t>(outfit.lookBody),
               static_cast<uint8_t>(outfit.lookLegs),
               static_cast<uint8_t>(outfit.lookFeet), dir, body_z, body_frame,
               spec.body);
  spec.has_mount = has_mount;
  bool mount_ok = false;
  if (has_mount) {
    mount_ok = fillMount(*mount_data);
  }
  spec.valid = (spec.body.cell_count > 0u || mount_ok);
  return spec;
}

SpriteFrame
UiOutfitSpriteCompositor::composeFromSpec(IO::ISpriteSource *src,
                                          const OutfitComposeSpec &spec) {
  if (!src || !spec.valid) {
    return {};
  }
  if (spec.mount_only) {
    return composePartFromSpec(src, spec.mount);
  }

  SpriteFrame body_frame_img = composePartFromSpec(src, spec.body);
  if (!spec.has_mount) {
    return body_frame_img;
  }

  SpriteFrame mount_img = composePartFromSpec(src, spec.mount);
  if (mount_img.empty()) {
    return body_frame_img;
  }
  if (body_frame_img.empty()) {
    return mount_img;
  }

  const int mx = static_cast<int>(spec.mount_offset_x);
  const int my = static_cast<int>(spec.mount_offset_y);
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

SpriteFrame UiOutfitSpriteCompositor::composeFrame(
    IO::ISpriteSource *src, const IO::DatItemFragment *outfit_data,
    const Domain::Outfit &outfit, int dir, int body_frame, bool body_walking,
    const IO::DatItemFragment *mount_data, int mount_frame,
    bool mount_walking) {
  if (!src) {
    return {};
  }
  const OutfitComposeSpec spec =
      buildComposeSpec(outfit_data, outfit, dir, body_frame, body_walking,
                       mount_data, mount_frame, mount_walking);
  return composeFromSpec(src, spec);
}

} // namespace MapEditor::Services
