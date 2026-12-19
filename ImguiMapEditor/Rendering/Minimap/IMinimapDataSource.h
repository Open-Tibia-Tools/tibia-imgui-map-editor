#pragma once

#include <cstdint>

namespace MapEditor {
namespace Domain {
class ChunkedMap;
}
namespace Services {
class ClientDataService;
}

namespace Rendering {

/**
 * Rectangle bounds for map regions (inclusive tile coordinates).
 */
struct MinimapBounds {
  int32_t min_x = 0;
  int32_t min_y = 0;
  int32_t max_x = 0;
  int32_t max_y = 0;

  [[nodiscard]] int32_t getWidth() const noexcept { return max_x - min_x + 1; }
  [[nodiscard]] int32_t getHeight() const noexcept { return max_y - min_y + 1; }

  [[nodiscard]] bool contains(int32_t x, int32_t y) const noexcept {
    return x >= min_x && x <= max_x && y >= min_y && y <= max_y;
  }
};

/**
 * Interface for minimap data sources.
 * Decouples MinimapRenderer from concrete map implementations while allowing
 * ChunkedMap-backed sources to expose sparse chunk access for GPU paging.
 */
class IMinimapDataSource {
public:
  virtual ~IMinimapDataSource() = default;

  virtual uint8_t getTileColor(int32_t x, int32_t y, int16_t z) const = 0;
  virtual MinimapBounds getMapBounds() const = 0;

  virtual uint64_t getMapKey() const {
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(this));
  }

  virtual const Domain::ChunkedMap *getChunkedMap() const { return nullptr; }
  virtual const Services::ClientDataService *getClientData() const {
    return nullptr;
  }

  virtual void getNominalMapDimensions(int32_t &out_w, int32_t &out_h) const {
    const MinimapBounds b = getMapBounds();
    out_w = b.getWidth();
    out_h = b.getHeight();
  }
};

} // namespace Rendering
} // namespace MapEditor
