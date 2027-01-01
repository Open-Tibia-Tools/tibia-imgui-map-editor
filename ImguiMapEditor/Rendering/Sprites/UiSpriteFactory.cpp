#include "UiSpriteFactory.h"
#include "Domain/PatternCalculator.h"
#include "Rendering/Core/GpuDevice.h"
#include "Services/Visual/SpriteUtils.h"
#include "UiOutfitSpriteCompositor.h"
#include "UiSpriteFactoryInternal.h"
#include "Utils/ImageBlending.h"
#include <algorithm>
#include <array>
#include <numeric>

namespace MapEditor::Services {

namespace UiSpriteDetail {

SpriteFrame compositeGridParts(const std::vector<DecodedGridPart> &parts,
                               const std::vector<int> &col_widths,
                               const std::vector<int> &row_heights,
                               const OccupiedGridBounds &bounds) {
  SpriteFrame out;
  if (!bounds.valid || bounds.width <= 0 || bounds.height <= 0 ||
      parts.empty()) {
    return out;
  }
  const int w = static_cast<int>(col_widths.size());
  const int h = static_cast<int>(row_heights.size());
  const int full_w = std::accumulate(col_widths.begin(), col_widths.end(), 0);
  const int full_h = std::accumulate(row_heights.begin(), row_heights.end(), 0);

  std::array<int, 16> stack_col_offsets{};
  std::vector<int> heap_col_offsets;
  int *col_offsets = stack_col_offsets.data();
  if (w > static_cast<int>(stack_col_offsets.size())) {
    heap_col_offsets.assign(static_cast<size_t>(w), 0);
    col_offsets = heap_col_offsets.data();
  }
  int ax = full_w;
  for (int cx = 0; cx < w; ++cx) {
    ax -= col_widths[static_cast<size_t>(cx)];
    col_offsets[cx] = ax;
  }
  std::array<int, 16> stack_row_offsets{};
  std::vector<int> heap_row_offsets;
  int *row_offsets = stack_row_offsets.data();
  if (h > static_cast<int>(stack_row_offsets.size())) {
    heap_row_offsets.assign(static_cast<size_t>(h), 0);
    row_offsets = heap_row_offsets.data();
  }
  int ay = full_h;
  for (int cy = 0; cy < h; ++cy) {
    ay -= row_heights[static_cast<size_t>(cy)];
    row_offsets[cy] = ay;
  }

  out.width = bounds.width;
  out.height = bounds.height;
  out.rgba.assign(static_cast<size_t>(out.width) * out.height * 4u, 0);

  for (const auto &part : parts) {
    const int dst_x = col_offsets[part.cx] +
                      (col_widths[static_cast<size_t>(part.cx)] -
                       static_cast<int>(part.spr.width)) -
                      bounds.origin_x;
    const int dst_y = row_offsets[part.cy] +
                      (row_heights[static_cast<size_t>(part.cy)] -
                       static_cast<int>(part.spr.height)) -
                      bounds.origin_y;
    Utils::ImageBlending::blendSpriteTile(
        part.spr.rgba_data.data(), part.spr.width, part.spr.height,
        out.rgba.data(), out.width, dst_x, dst_y, out.height);
  }
  return out;
}

} // namespace UiSpriteDetail

namespace {

using UiSpriteDetail::compositeGridParts;
using UiSpriteDetail::DecodedGridPart;

bool gatherItemParts(IO::ISpriteSource *src, const Domain::ItemType &type,
                     uint8_t px, uint8_t py, uint8_t pz, int frame,
                     std::vector<DecodedGridPart> &out_parts,
                     std::vector<int> &col_widths,
                     std::vector<int> &row_heights,
                     std::vector<bool> &occupied) {
  out_parts.clear();
  const int w = std::max<int>(1, type.width);
  const int h = std::max<int>(1, type.height);
  const int layers = std::max<int>(1, type.layers);
  col_widths.assign(static_cast<size_t>(w), 32);
  row_heights.assign(static_cast<size_t>(h), 32);
  occupied.assign(static_cast<size_t>(w) * static_cast<size_t>(h), false);

  bool any_visible = false;
  for (int cy = 0; cy < h; ++cy) {
    for (int cx = 0; cx < w; ++cx) {
      for (int layer = 0; layer < layers; ++layer) {
        const size_t idx = Visual::SpriteUtils::getSpriteIndex(
            &type, cx, cy, layer, px, py, pz, frame);
        if (idx >= type.sprite_ids.size()) {
          continue;
        }
        const uint32_t sid = type.sprite_ids[idx];
        if (sid == 0) {
          continue;
        }
        auto decoded = Visual::SpriteUtils::loadDecodedSprite(src, sid);
        if (!decoded || !decoded->valid() ||
            !UiSpriteFactory::hasVisiblePixels(*decoded)) {
          continue;
        }
        col_widths[static_cast<size_t>(cx)] = std::max(
            col_widths[static_cast<size_t>(cx)], static_cast<int>(decoded->width));
        row_heights[static_cast<size_t>(cy)] = std::max(
            row_heights[static_cast<size_t>(cy)], static_cast<int>(decoded->height));
        occupied[static_cast<size_t>(cy) * static_cast<size_t>(w) +
                 static_cast<size_t>(cx)] = true;
        out_parts.push_back(DecodedGridPart{cx, cy, std::move(*decoded)});
        any_visible = true;
      }
    }
  }
  return any_visible;
}

} // namespace

UiSpriteFactory::UiSpriteFactory(
    std::shared_ptr<IO::ISpriteSource> sprite_source)
    : sprite_source_(std::move(sprite_source)) {}

void UiSpriteFactory::retireCachedTextures() noexcept {
  if (device_ != nullptr && device_->isValid()) {
    for (auto &[key, entry] : texture_cache_) {
      if (entry.texture) {
        device_->deferReleaseTexture(entry.texture->releaseGpuHandle());
      }
    }
  }
  texture_cache_.clear();
  tex_lru_order_.clear();
  active_tex_limit_ = kBaseTextureCacheLimit;
  budget_frame_epoch_ = UINT64_MAX;
  animated_uploads_in_frame_ = 0u;
  total_uploads_in_frame_ = 0u;
}

void UiSpriteFactory::syncUploadBudget() noexcept {
  if (device_ == nullptr || !device_->isValid()) {
    return;
  }
  const uint64_t epoch = device_->frameEpoch();
  if (epoch != budget_frame_epoch_) {
    budget_frame_epoch_ = epoch;
    animated_uploads_in_frame_ = 0u;
    total_uploads_in_frame_ = 0u;
  }
}

Rendering::Texture *UiSpriteFactory::findCachedTexture(uint64_t key) {
  if (auto it = texture_cache_.find(key); it != texture_cache_.end()) {
    tex_lru_order_.splice(tex_lru_order_.begin(), tex_lru_order_,
                          it->second.lru_it);
    return it->second.texture.get();
  }
  return nullptr;
}

void UiSpriteFactory::setGpuDevice(Rendering::GpuDevice *device) {
  if (device_ != device) {
    retireCachedTextures();
    device_ = device;
  }
}

bool UiSpriteFactory::hasVisiblePixels(const IO::DecodedSprite &spr) noexcept {
  for (size_t i = 3; i < spr.rgba_data.size(); i += 4) {
    if (spr.rgba_data[i] != 0) {
      return true;
    }
  }
  return false;
}

OccupiedGridBounds UiSpriteFactory::computeOccupiedGridBounds(
    const std::vector<int> &col_widths, const std::vector<int> &row_heights,
    const std::vector<bool> &cell_occupied) {
  OccupiedGridBounds out;
  const int w = static_cast<int>(col_widths.size());
  const int h = static_cast<int>(row_heights.size());
  if (w <= 0 || h <= 0 ||
      cell_occupied.size() < static_cast<size_t>(w) * static_cast<size_t>(h)) {
    return out;
  }

  // Keep 1x1 sprites uncropped to preserve edge alignment on borders/walls
  if (w == 1 && h == 1) {
    if (!cell_occupied[0]) {
      return out;
    }
    out.min_col = out.max_col = 0;
    out.min_row = out.max_row = 0;
    out.origin_x = out.origin_y = 0;
    out.width = col_widths[0];
    out.height = row_heights[0];
    out.valid = (out.width > 0 && out.height > 0);
    return out;
  }

  int full_w = std::accumulate(col_widths.begin(), col_widths.end(), 0);
  int full_h = std::accumulate(row_heights.begin(), row_heights.end(), 0);
  std::array<int, 16> stack_col_left{};
  std::vector<int> heap_col_left;
  int *col_left = stack_col_left.data();
  if (w > static_cast<int>(stack_col_left.size())) {
    heap_col_left.assign(static_cast<size_t>(w), 0);
    col_left = heap_col_left.data();
  }
  int ax = full_w;
  for (int cx = 0; cx < w; ++cx) {
    ax -= col_widths[static_cast<size_t>(cx)];
    col_left[cx] = ax;
  }
  std::array<int, 16> stack_row_top{};
  std::vector<int> heap_row_top;
  int *row_top = stack_row_top.data();
  if (h > static_cast<int>(stack_row_top.size())) {
    heap_row_top.assign(static_cast<size_t>(h), 0);
    row_top = heap_row_top.data();
  }
  int ay = full_h;
  for (int cy = 0; cy < h; ++cy) {
    ay -= row_heights[static_cast<size_t>(cy)];
    row_top[cy] = ay;
  }

  int min_x = full_w, min_y = full_h, max_x = 0, max_y = 0;
  bool any = false;
  for (int cy = 0; cy < h; ++cy) {
    for (int cx = 0; cx < w; ++cx) {
      if (!cell_occupied[static_cast<size_t>(cy) * static_cast<size_t>(w) +
                         static_cast<size_t>(cx)]) {
        continue;
      }
      const int x0 = col_left[cx];
      const int y0 = row_top[cy];
      const int x1 = x0 + col_widths[static_cast<size_t>(cx)];
      const int y1 = y0 + row_heights[static_cast<size_t>(cy)];
      if (!any) {
        min_x = x0; min_y = y0; max_x = x1; max_y = y1;
        out.min_col = out.max_col = cx;
        out.min_row = out.max_row = cy;
        any = true;
      } else {
        min_x = std::min(min_x, x0); min_y = std::min(min_y, y0);
        max_x = std::max(max_x, x1); max_y = std::max(max_y, y1);
        out.min_col = std::min(out.min_col, cx);
        out.max_col = std::max(out.max_col, cx);
        out.min_row = std::min(out.min_row, cy);
        out.max_row = std::max(out.max_row, cy);
      }
    }
  }
  if (!any) {
    return out;
  }
  out.origin_x = min_x;
  out.origin_y = min_y;
  out.width = max_x - min_x;
  out.height = max_y - min_y;
  out.valid = (out.width > 0 && out.height > 0);
  return out;
}

SpriteGridSpan UiSpriteFactory::queryItemSpriteGridSpan(
    IO::ISpriteSource *sprite_source, const Domain::ItemType &item,
    bool hangableAltPattern) {
  const int gridCols = std::max<int>(1, item.width);
  const int gridRows = std::max<int>(1, item.height);
  const auto clampSpan = [](int value) noexcept -> uint8_t {
    return static_cast<uint8_t>(std::clamp(value, 1, 255));
  };
  const SpriteGridSpan fallback{
      .spanX = clampSpan(gridCols),
      .spanY = clampSpan(gridRows),
      .offsetX = item.draw_offset_x,
      .offsetY = item.draw_offset_y,
  };
  if (!sprite_source || item.sprite_ids.empty()) {
    return fallback;
  }

  const uint8_t patX =
      ((item.isHangable() || hangableAltPattern) && item.pattern_x > 1)
          ? uint8_t{1}
          : uint8_t{0};
  const int layers = std::max<int>(1, item.layers);

  if (gridCols == 1 && gridRows == 1) {
    int maxW = 32;
    int maxH = 32;
    for (int layer = 0; layer < layers; ++layer) {
      const size_t idx = Visual::SpriteUtils::getSpriteIndex(
          &item, 0, 0, layer, patX, 0, 0, 0);
      if (idx >= item.sprite_ids.size()) {
        continue;
      }
      const uint32_t sid = item.sprite_ids[idx];
      if (sid == 0) {
        continue;
      }
      const auto [w, h] = sprite_source->getSpriteDimensions(sid);
      maxW = std::max(maxW, static_cast<int>(w));
      maxH = std::max(maxH, static_cast<int>(h));
    }
    return SpriteGridSpan{
        .spanX = clampSpan((maxW + 31) / 32),
        .spanY = clampSpan((maxH + 31) / 32),
        .offsetX = item.draw_offset_x,
        .offsetY = item.draw_offset_y,
    };
  }
  std::vector<int> colWidths(static_cast<size_t>(gridCols), 32);
  std::vector<int> rowHeights(static_cast<size_t>(gridRows), 32);
  std::vector<bool> cellOccupied(
      static_cast<size_t>(gridCols) * static_cast<size_t>(gridRows), false);

  for (int cy = 0; cy < gridRows; ++cy) {
    for (int cx = 0; cx < gridCols; ++cx) {
      const size_t cellIdx =
          static_cast<size_t>(cy) * static_cast<size_t>(gridCols) +
          static_cast<size_t>(cx);
      for (int layer = 0; layer < layers; ++layer) {
        const size_t idx = Visual::SpriteUtils::getSpriteIndex(
            &item, cx, cy, layer, patX, 0, 0, 0);
        if (idx >= item.sprite_ids.size()) {
          continue;
        }
        const uint32_t sid = item.sprite_ids[idx];
        if (sid == 0) {
          continue;
        }
        auto decoded =
            Visual::SpriteUtils::loadDecodedSprite(sprite_source, sid);
        if (!decoded || !decoded->valid() || !hasVisiblePixels(*decoded)) {
          continue;
        }
        colWidths[static_cast<size_t>(cx)] = std::max(
            colWidths[static_cast<size_t>(cx)], static_cast<int>(decoded->width));
        rowHeights[static_cast<size_t>(cy)] = std::max(
            rowHeights[static_cast<size_t>(cy)], static_cast<int>(decoded->height));
        cellOccupied[cellIdx] = true;
        break;
      }
    }
  }

  const OccupiedGridBounds bounds =
      computeOccupiedGridBounds(colWidths, rowHeights, cellOccupied);
  if (!bounds.valid) {
    return fallback;
  }
  const int fullW = std::accumulate(colWidths.begin(), colWidths.end(), 0);
  const int fullH = std::accumulate(rowHeights.begin(), rowHeights.end(), 0);
  const int trimRightPx =
      std::max(0, fullW - (bounds.origin_x + bounds.width));
  const int trimBottomPx =
      std::max(0, fullH - (bounds.origin_y + bounds.height));
  return SpriteGridSpan{
      .spanX = clampSpan((bounds.width + 31) / 32),
      .spanY = clampSpan((bounds.height + 31) / 32),
      .offsetX = static_cast<int16_t>(std::clamp<int>(
          static_cast<int>(item.draw_offset_x) + trimRightPx, -32768, 32767)),
      .offsetY = static_cast<int16_t>(std::clamp<int>(
          static_cast<int>(item.draw_offset_y) + trimBottomPx, -32768, 32767)),
  };
}

SpriteGridSpan UiSpriteFactory::queryItemSpriteGridSpan(
    const Domain::ItemType &item, bool hangableAltPattern) const {
  return queryItemSpriteGridSpan(sprite_source_.get(), item,
                                 hangableAltPattern);
}

uint64_t UiSpriteFactory::makeItemKey(uint32_t item_id, uint8_t pat_x,
                                      uint8_t pat_y, uint8_t pat_z,
                                      int frame) noexcept {
  const uint64_t f_bits = static_cast<uint64_t>(frame & 0x3FFF) << 48;
  return (1ULL << 62) | f_bits |
         ((static_cast<uint64_t>(item_id) & 0x3FFFFFFULL) << 12) |
         ((static_cast<uint64_t>(pat_y) & 0xFULL) << 8) |
         ((static_cast<uint64_t>(pat_x) & 0xFULL) << 4) |
         (static_cast<uint64_t>(pat_z) & 0xFULL);
}

SpriteFrame UiSpriteFactory::composeItemFrame(
    IO::ISpriteSource *src, const Domain::ItemType *type,
    std::optional<uint16_t> subtype, int frame,
    Domain::FluidMapping fluid_mapping) {
  if (!src || !type || type->sprite_ids.empty()) {
    return {};
  }
  const auto pat = Domain::calculateUiPattern(*type, subtype, fluid_mapping);
  const int safe_frames = std::max<int>(1, type->frames);
  const int req_frame = ((frame % safe_frames) + safe_frames) % safe_frames;

  std::vector<DecodedGridPart> parts;
  std::vector<int> col_widths, row_heights;
  std::vector<bool> occupied;

  uint8_t use_px = pat.x, use_py = pat.y, use_pz = pat.z;
  int use_frame = req_frame;
  bool ok = gatherItemParts(src, *type, use_px, use_py, use_pz, use_frame,
                            parts, col_widths, row_heights, occupied);
  if (!ok && (use_px != 0 || use_py != 0 || use_pz != 0)) {
    use_px = use_py = use_pz = 0;
    ok = gatherItemParts(src, *type, 0, 0, 0, use_frame, parts, col_widths,
                         row_heights, occupied);
  }
  if (!ok && safe_frames > 1) {
    for (int f = 0; f < safe_frames && !ok; ++f) {
      if (f == use_frame) {
        continue;
      }
      if (gatherItemParts(src, *type, use_px, use_py, use_pz, f, parts,
                          col_widths, row_heights, occupied)) {
        use_frame = f;
        ok = true;
      }
    }
  }
  if (!ok) {
    return {};
  }

  // For animated multi-tile sprites, union cell occupancy across all frames so icons never jump
  const int w = std::max<int>(1, type->width);
  const int h = std::max<int>(1, type->height);
  if (safe_frames > 1 && (w > 1 || h > 1)) {
    std::vector<DecodedGridPart> tmp_parts;
    std::vector<int> tmp_cw, tmp_rh;
    std::vector<bool> tmp_occ;
    for (int f = 0; f < safe_frames; ++f) {
      if (f == use_frame) {
        continue;
      }
      if (gatherItemParts(src, *type, use_px, use_py, use_pz, f, tmp_parts,
                          tmp_cw, tmp_rh, tmp_occ)) {
        for (size_t i = 0; i < occupied.size(); ++i) {
          occupied[i] = occupied[i] || tmp_occ[i];
          if (i < col_widths.size()) {
            col_widths[i] = std::max(col_widths[i], tmp_cw[i]);
          }
          if (i < row_heights.size()) {
            row_heights[i] = std::max(row_heights[i], tmp_rh[i]);
          }
        }
      }
    }
  }

  const auto bounds =
      computeOccupiedGridBounds(col_widths, row_heights, occupied);
  return compositeGridParts(parts, col_widths, row_heights, bounds);
}

const SpriteFrame &UiSpriteFactory::getItemFrame(
    const Domain::ItemType *type, std::optional<uint16_t> subtype, int frame,
    std::optional<Domain::FluidMapping> fluid_mapping) {
  static const SpriteFrame kEmpty{};
  if (!sprite_source_ || !type || type->sprite_ids.empty()) {
    return kEmpty;
  }
  const Domain::FluidMapping eff_mapping =
      fluid_mapping.value_or(fluid_mapping_);
  const auto pat = Domain::calculateUiPattern(*type, subtype, eff_mapping);
  const uint32_t key_id = (type->server_id != 0) ? type->server_id
                                                 : type->client_id;
  const uint64_t key = makeItemKey(key_id, pat.x, pat.y, pat.z, frame);
  if (const auto *cached = frame_cache_.find(key)) {
    return *cached;
  }
  return frame_cache_.insert(
      key, composeItemFrame(sprite_source_.get(), type, subtype, frame,
                            eff_mapping));
}

Rendering::Texture *UiSpriteFactory::getOrUploadTexture(
    uint64_t key, const SpriteFrame &frame, bool is_animated_frame) {
  if (device_ == nullptr || !device_->isValid()) {
    return nullptr;
  }
  if (auto *cached_tex = findCachedTexture(key)) {
    return cached_tex;
  }
  if (frame.empty()) {
    return nullptr;
  }
  if (is_animated_frame && active_tex_limit_ < kMaxTextureCacheLimit) {
    active_tex_limit_ = kMaxTextureCacheLimit;
  }
  auto tex = std::make_unique<Rendering::Texture>();
  if (!tex->create(*device_, frame.width, frame.height, frame.rgba.data())) {
    return nullptr;
  }
  if (device_->isFrameTextureUploadsOpen()) {
    syncUploadBudget();
    ++total_uploads_in_frame_;
    if (is_animated_frame) {
      ++animated_uploads_in_frame_;
    }
  }
  Rendering::Texture *ptr = tex.get();
  tex_lru_order_.push_front(key);
  texture_cache_.emplace(key,
                         TexEntry{std::move(tex), tex_lru_order_.begin()});
  while (texture_cache_.size() > active_tex_limit_ && !tex_lru_order_.empty()) {
    const uint64_t oldest = tex_lru_order_.back();
    tex_lru_order_.pop_back();
    if (auto evict_it = texture_cache_.find(oldest);
        evict_it != texture_cache_.end()) {
      if (evict_it->second.texture) {
        device_->deferReleaseTexture(
            evict_it->second.texture->releaseGpuHandle());
      }
      texture_cache_.erase(evict_it);
    }
  }
  return ptr;
}

Rendering::Texture *UiSpriteFactory::getItemTexture(
    const Domain::ItemType *type, std::optional<uint16_t> subtype, int frame,
    std::optional<Domain::FluidMapping> fluid_mapping) {
  if (device_ == nullptr || !device_->isValid() || !sprite_source_ || !type ||
      type->sprite_ids.empty()) {
    return nullptr;
  }
  const Domain::FluidMapping eff_mapping =
      fluid_mapping.value_or(fluid_mapping_);
  const auto pat = Domain::calculateUiPattern(*type, subtype, eff_mapping);
  const uint32_t key_id = (type->server_id != 0) ? type->server_id
                                                 : type->client_id;
  const uint64_t key = makeItemKey(key_id, pat.x, pat.y, pat.z, frame);
  if (auto *cached_tex = findCachedTexture(key)) {
    return cached_tex;
  }
  const bool is_anim = (frame > 0);
  if (device_->isFrameTextureUploadsOpen()) {
    syncUploadBudget();
    if ((is_anim &&
         animated_uploads_in_frame_ >= kMaxAnimatedUploadsPerFrame) ||
        total_uploads_in_frame_ >= kMaxTotalUploadsPerFrame) {
      if (is_anim) {
        const uint64_t key0 = makeItemKey(key_id, pat.x, pat.y, pat.z, 0);
        if (auto *tex0 = findCachedTexture(key0)) {
          return tex0;
        }
        if (total_uploads_in_frame_ < kMaxTotalUploadsPerFrame) {
          const SpriteFrame &frame0 =
              getItemFrame(type, subtype, 0, eff_mapping);
          return getOrUploadTexture(key0, frame0, false);
        }
      }
      return nullptr;
    }
  }
  const SpriteFrame &composed =
      getItemFrame(type, subtype, frame, eff_mapping);
  return getOrUploadTexture(key, composed, is_anim);
}

uint64_t UiSpriteFactory::makeOutfitKey(uint32_t outfit_id,
                                        const Domain::Outfit &outfit, int dir,
                                        int body_frame, int mount_frame,
                                        bool body_walking, bool mount_walking,
                                        uint32_t mount_id) noexcept {
  return UiOutfitSpriteCompositor::makeKey(outfit_id, outfit, dir, body_frame,
                                           mount_frame, body_walking,
                                           mount_walking, mount_id);
}

SpriteFrame UiSpriteFactory::composeOutfitFrame(
    IO::ISpriteSource *src, const IO::DatItemFragment *outfit_data,
    const Domain::Outfit &outfit, int dir, int body_frame, bool body_walking,
    const IO::DatItemFragment *mount_data, int mount_frame,
    bool mount_walking) {
  return UiOutfitSpriteCompositor::composeFrame(
      src, outfit_data, outfit, dir, body_frame, body_walking, mount_data,
      mount_frame, mount_walking);
}

Rendering::Texture *UiSpriteFactory::getOutfitTexture(
    const IO::DatItemFragment *outfit_data, const Domain::Outfit &outfit,
    int dir, int body_frame, bool body_walking,
    const IO::DatItemFragment *mount_data, int mount_frame,
    bool mount_walking) {
  if (device_ == nullptr || !device_->isValid() || !sprite_source_) {
    return nullptr;
  }
  const bool mount_only = UiOutfitSpriteCompositor::isMountOnlyRequest(
      outfit_data, outfit, mount_data);
  if (!mount_only && !outfit_data) {
    return nullptr;
  }
  const uint32_t outfit_id = (!mount_only && outfit_data) ? outfit_data->id : 0u;
  const uint32_t mount_id = mount_data ? mount_data->id : 0u;
  const int key_body_frame = mount_only ? 0 : body_frame;
  const bool key_body_walk = !mount_only && body_walking;
  const uint64_t key =
      makeOutfitKey(outfit_id, outfit, dir, key_body_frame, mount_frame,
                    key_body_walk, mount_walking, mount_id);
  if (auto *cached_tex = findCachedTexture(key)) {
    return cached_tex;
  }
  const bool is_anim = (key_body_frame > 0 || mount_frame > 0);
  if (device_->isFrameTextureUploadsOpen()) {
    syncUploadBudget();
    if ((is_anim &&
         animated_uploads_in_frame_ >= kMaxAnimatedUploadsPerFrame) ||
        total_uploads_in_frame_ >= kMaxTotalUploadsPerFrame) {
      if (is_anim) {
        const uint64_t key0 =
            makeOutfitKey(outfit_id, outfit, dir, 0, 0, key_body_walk,
                          mount_walking, mount_id);
        if (auto *tex0 = findCachedTexture(key0)) {
          return tex0;
        }
        if (total_uploads_in_frame_ < kMaxTotalUploadsPerFrame) {
          const SpriteFrame *cached0 = frame_cache_.find(key0);
          const SpriteFrame &composed0 =
              cached0
                  ? *cached0
                  : frame_cache_.insert(
                        key0, composeOutfitFrame(sprite_source_.get(),
                                                 outfit_data, outfit, dir, 0,
                                                 body_walking, mount_data, 0,
                                                 mount_walking));
          return getOrUploadTexture(key0, composed0, false);
        }
      }
      return nullptr;
    }
  }
  const SpriteFrame *cached = frame_cache_.find(key);
  const SpriteFrame &composed =
      cached ? *cached
             : frame_cache_.insert(
                   key, composeOutfitFrame(sprite_source_.get(), outfit_data,
                                           outfit, dir, body_frame,
                                           body_walking, mount_data,
                                           mount_frame, mount_walking));
  return getOrUploadTexture(key, composed, is_anim);
}

void UiSpriteFactory::ensureGeneration(uint64_t generation) {
  if (frame_cache_.generation() != generation) {
    clearCache();
    frame_cache_.ensureGeneration(generation);
  }
}

void UiSpriteFactory::clearCache() {
  frame_cache_.clear();
  retireCachedTextures();
}

} // namespace MapEditor::Services
