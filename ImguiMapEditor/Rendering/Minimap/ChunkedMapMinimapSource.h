#pragma once

#include "IMinimapDataSource.h"

namespace MapEditor {

namespace Domain {
class ChunkedMap;
}

namespace Services {
class ClientDataService;
}

namespace Rendering {

/**
 * Minimap data source backed by ChunkedMap.
 * Computes bounds in O(chunks) and resolves tile colors via the shared
 * Services::resolveTileMinimapColor helper.
 */
class ChunkedMapMinimapSource : public IMinimapDataSource {
public:
  ChunkedMapMinimapSource(const Domain::ChunkedMap *map,
                          const Services::ClientDataService *client_data);
  ~ChunkedMapMinimapSource() override = default;

  uint8_t getTileColor(int32_t x, int32_t y, int16_t z) const override;
  MinimapBounds getMapBounds() const override;

  uint64_t getMapKey() const override;
  const Domain::ChunkedMap *getChunkedMap() const override { return map_; }
  const Services::ClientDataService *getClientData() const override {
    return client_data_;
  }
  void getNominalMapDimensions(int32_t &out_w, int32_t &out_h) const override;

private:
  const Domain::ChunkedMap *map_ = nullptr;
  const Services::ClientDataService *client_data_ = nullptr;
};

} // namespace Rendering
} // namespace MapEditor
