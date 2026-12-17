#include "Rendering/Resources/AtlasShelfAllocator.h"

#include <algorithm>

namespace MapEditor {
namespace Rendering {

AtlasShelfAllocator::AtlasShelfAllocator() {
  reset(Config::Rendering::MAX_ATLAS_LAYERS);
}

bool AtlasShelfAllocator::validateDimensions(int pixel_width, int pixel_height,
                                               int &out_slot_w,
                                               int &out_slot_h) noexcept {
  if (pixel_width < BASE_SLOT_SIZE || pixel_height < BASE_SLOT_SIZE ||
      pixel_width > MAX_SPRITE_SIZE || pixel_height > MAX_SPRITE_SIZE) {
    return false;
  }
  if (pixel_width % BASE_SLOT_SIZE != 0 || pixel_height % BASE_SLOT_SIZE != 0) {
    return false;
  }

  out_slot_w = pixel_width / BASE_SLOT_SIZE;
  out_slot_h = pixel_height / BASE_SLOT_SIZE;
  return true;
}

void AtlasShelfAllocator::reset(int max_layers) {
  max_layers_ = std::max(0, max_layers);
  active_sprites_ = 0;
  active_1x1_layer_.reset();
  layers_.clear();
  free_1x1_slots_.clear();
  for (auto &bucket : buckets_) {
    bucket.free_slots.clear();
    bucket.shelves.clear();
  }
}

bool AtlasShelfAllocator::isAreaState(int layer, int slot_x, int slot_y,
                                      int slot_w, int slot_h,
                                      bool expected_occupied) const noexcept {
  if (layer < 0 || layer >= static_cast<int>(layers_.size())) {
    return false;
  }
  if (slot_w <= 0 || slot_h <= 0 || slot_w > MAX_SPRITE_CELLS ||
      slot_h > MAX_SPRITE_CELLS) {
    return false;
  }
  if (slot_x < 0 || slot_y < 0 || slot_x + slot_w > SLOTS_PER_ROW ||
      slot_y + slot_h > SLOTS_PER_ROW) {
    return false;
  }

  const auto &occupancy = layers_[static_cast<size_t>(layer)].occupancy;
  for (int y = 0; y < slot_h; ++y) {
    for (int x = 0; x < slot_w; ++x) {
      const size_t bit = static_cast<size_t>(slot_y + y) * SLOTS_PER_ROW +
                         static_cast<size_t>(slot_x + x);
      const bool is_set =
          (occupancy[bit >> 6] & (uint64_t{1} << (bit & 63))) != 0;
      if (is_set != expected_occupied) {
        return false;
      }
    }
  }

  return true;
}

void AtlasShelfAllocator::setAreaOccupied(int layer, int slot_x, int slot_y,
                                          int slot_w, int slot_h,
                                          bool occupied) noexcept {
  auto &occupancy = layers_[static_cast<size_t>(layer)].occupancy;
  for (int y = 0; y < slot_h; ++y) {
    for (int x = 0; x < slot_w; ++x) {
      const size_t bit = static_cast<size_t>(slot_y + y) * SLOTS_PER_ROW +
                         static_cast<size_t>(slot_x + x);
      const uint64_t mask = uint64_t{1} << (bit & 63);
      if (occupied) {
        occupancy[bit >> 6] |= mask;
      } else {
        occupancy[bit >> 6] &= ~mask;
      }
    }
  }
}

std::optional<AtlasShelfAllocator::Placement>
AtlasShelfAllocator::tryAllocateExisting(int slot_w, int slot_h) {
  if (slot_w <= 0 || slot_h <= 0 || slot_w > MAX_SPRITE_CELLS ||
      slot_h > MAX_SPRITE_CELLS) {
    return std::nullopt;
  }

  if (slot_w == 1 && slot_h == 1) {
    while (!free_1x1_slots_.empty()) {
      const Placement candidate = free_1x1_slots_.back();
      free_1x1_slots_.pop_back();
      if (isAreaState(candidate.layer, candidate.slot_x, candidate.slot_y, 1, 1,
                      false)) {
        setAreaOccupied(candidate.layer, candidate.slot_x, candidate.slot_y, 1,
                        1, true);
        ++active_sprites_;
        return candidate;
      }
    }

    if (!active_1x1_layer_.has_value() || *active_1x1_layer_ < 0 ||
        *active_1x1_layer_ >= static_cast<int>(layers_.size()) ||
        layers_[static_cast<size_t>(*active_1x1_layer_)].role !=
            LayerRole::Uniform1x1 ||
        layers_[static_cast<size_t>(*active_1x1_layer_)].next_1x1_slot >=
            SLOTS_PER_LAYER) {
      active_1x1_layer_.reset();
      for (int i = 0; i < static_cast<int>(layers_.size()); ++i) {
        const auto &layer_state = layers_[static_cast<size_t>(i)];
        if (layer_state.role == LayerRole::Uniform1x1 &&
            layer_state.next_1x1_slot < SLOTS_PER_LAYER) {
          active_1x1_layer_ = i;
          break;
        }
      }
    }

    if (active_1x1_layer_.has_value()) {
      const int target_layer = *active_1x1_layer_;
      auto &layer_state = layers_[static_cast<size_t>(target_layer)];
      const int slot_idx = layer_state.next_1x1_slot++;
      const int slot_x = slot_idx % SLOTS_PER_ROW;
      const int slot_y = slot_idx / SLOTS_PER_ROW;
      if (!isAreaState(target_layer, slot_x, slot_y, 1, 1, false)) {
        return std::nullopt;
      }
      setAreaOccupied(target_layer, slot_x, slot_y, 1, 1, true);
      ++active_sprites_;
      return Placement{
          .layer = target_layer,
          .slot_x = slot_x,
          .slot_y = slot_y,
          .slot_w = 1,
          .slot_h = 1,
      };
    }

    return std::nullopt;
  }

  SizeBucket &bucket = buckets_[bucketIndex(slot_w, slot_h)];

  while (!bucket.free_slots.empty()) {
    const Placement candidate = bucket.free_slots.back();
    bucket.free_slots.pop_back();
    if (isAreaState(candidate.layer, candidate.slot_x, candidate.slot_y, slot_w,
                    slot_h, false)) {
      setAreaOccupied(candidate.layer, candidate.slot_x, candidate.slot_y,
                      slot_w, slot_h, true);
      ++active_sprites_;
      return candidate;
    }
  }

  while (!bucket.shelves.empty()) {
    Shelf &shelf = bucket.shelves.back();
    if (shelf.layer.has_value() && shelf.next_x + slot_w <= SLOTS_PER_ROW) {
      const int slot_x = shelf.next_x;
      shelf.next_x += slot_w;
      const int layer = *shelf.layer;
      const int shelf_y = shelf.shelf_y;
      if (shelf.next_x + slot_w > SLOTS_PER_ROW) {
        bucket.shelves.pop_back();
      }
      if (!isAreaState(layer, slot_x, shelf_y, slot_w, slot_h, false)) {
        return std::nullopt;
      }
      setAreaOccupied(layer, slot_x, shelf_y, slot_w, slot_h, true);
      ++active_sprites_;
      return Placement{
          .layer = layer,
          .slot_x = slot_x,
          .slot_y = shelf_y,
          .slot_w = slot_w,
          .slot_h = slot_h,
      };
    }
    bucket.shelves.pop_back();
  }

  for (int i = 0; i < static_cast<int>(layers_.size()); ++i) {
    auto &layer_state = layers_[static_cast<size_t>(i)];
    if (layer_state.role == LayerRole::MultiCellShelf &&
        (SLOTS_PER_ROW - layer_state.next_free_row) >= slot_h) {
      const int shelf_y = layer_state.next_free_row;
      layer_state.next_free_row += slot_h;
      if (slot_w + slot_w <= SLOTS_PER_ROW) {
        bucket.shelves.push_back(Shelf{
            .layer = i,
            .shelf_y = shelf_y,
            .next_x = slot_w,
        });
      }
      if (!isAreaState(i, 0, shelf_y, slot_w, slot_h, false)) {
        return std::nullopt;
      }
      setAreaOccupied(i, 0, shelf_y, slot_w, slot_h, true);
      ++active_sprites_;
      return Placement{
          .layer = i,
          .slot_x = 0,
          .slot_y = shelf_y,
          .slot_w = slot_w,
          .slot_h = slot_h,
      };
    }
  }

  return std::nullopt;
}

std::optional<int> AtlasShelfAllocator::addLayer(LayerRole role) {
  if (static_cast<int>(layers_.size()) >= max_layers_) {
    return std::nullopt;
  }

  const int new_index = static_cast<int>(layers_.size());
  layers_.push_back(LayerState{
      .role = role,
  });
  if (role == LayerRole::Uniform1x1 && !active_1x1_layer_.has_value()) {
    active_1x1_layer_ = new_index;
  }
  return new_index;
}

std::optional<AtlasShelfAllocator::Placement>
AtlasShelfAllocator::allocateInNewLayer(int layer, int slot_w, int slot_h) {
  if (layer < 0 || layer >= static_cast<int>(layers_.size())) {
    return std::nullopt;
  }
  if (slot_w <= 0 || slot_h <= 0 || slot_w > MAX_SPRITE_CELLS ||
      slot_h > MAX_SPRITE_CELLS) {
    return std::nullopt;
  }

  auto &layer_state = layers_[static_cast<size_t>(layer)];
  if (slot_w == 1 && slot_h == 1) {
    if (layer_state.role != LayerRole::Uniform1x1 ||
        layer_state.next_1x1_slot >= SLOTS_PER_LAYER) {
      return std::nullopt;
    }
    const int slot_idx = layer_state.next_1x1_slot++;
    const int slot_x = slot_idx % SLOTS_PER_ROW;
    const int slot_y = slot_idx / SLOTS_PER_ROW;
    if (!isAreaState(layer, slot_x, slot_y, 1, 1, false)) {
      return std::nullopt;
    }
    setAreaOccupied(layer, slot_x, slot_y, 1, 1, true);
    ++active_sprites_;
    active_1x1_layer_ = layer;
    return Placement{
        .layer = layer,
        .slot_x = slot_x,
        .slot_y = slot_y,
        .slot_w = 1,
        .slot_h = 1,
    };
  }

  if (layer_state.role != LayerRole::MultiCellShelf ||
      (SLOTS_PER_ROW - layer_state.next_free_row) < slot_h) {
    return std::nullopt;
  }

  const int shelf_y = layer_state.next_free_row;
  layer_state.next_free_row += slot_h;

  if (!isAreaState(layer, 0, shelf_y, slot_w, slot_h, false)) {
    return std::nullopt;
  }

  if (slot_w + slot_w <= SLOTS_PER_ROW) {
    buckets_[bucketIndex(slot_w, slot_h)].shelves.push_back(Shelf{
        .layer = layer,
        .shelf_y = shelf_y,
        .next_x = slot_w,
    });
  }

  setAreaOccupied(layer, 0, shelf_y, slot_w, slot_h, true);
  ++active_sprites_;
  return Placement{
      .layer = layer,
      .slot_x = 0,
      .slot_y = shelf_y,
      .slot_w = slot_w,
      .slot_h = slot_h,
  };
}

bool AtlasShelfAllocator::free(int layer, int slot_x, int slot_y, int slot_w,
                               int slot_h) {
  if (!isAreaState(layer, slot_x, slot_y, slot_w, slot_h, true)) {
    return false;
  }

  setAreaOccupied(layer, slot_x, slot_y, slot_w, slot_h, false);
  active_sprites_ = std::max(0, active_sprites_ - 1);

  const Placement freed{
      .layer = layer,
      .slot_x = slot_x,
      .slot_y = slot_y,
      .slot_w = slot_w,
      .slot_h = slot_h,
  };

  if (slot_w == 1 && slot_h == 1 &&
      layers_[static_cast<size_t>(layer)].role == LayerRole::Uniform1x1) {
    free_1x1_slots_.push_back(freed);
  } else {
    buckets_[bucketIndex(slot_w, slot_h)].free_slots.push_back(freed);
  }

  return true;
}

} // namespace Rendering
} // namespace MapEditor
