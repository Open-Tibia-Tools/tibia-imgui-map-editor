#pragma once

#include <cstdint>
#include <imgui.h>
#include <unordered_map>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Domain {
class Chunk;
class ChunkedMap;
class ICoordinateTransformer;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
}

namespace MapEditor::Rendering {

/**
 * Renders padlock overlays (red = locked, green = unlocked) on doors when
 * ViewSettings::highlight_locked_doors is enabled.
 * Mirrors RME Redux DoorIndicatorDrawer alignment anchoring:
 *   - Horizontal / SouthT / NorthT wall -> west border midpoint
 *   - Vertical / WestT / EastT wall     -> north border midpoint
 *   - Otherwise                         -> tile center
 * Uses per-chunk content-versioned caching over visible chunks only so map
 * edits rebuild just the touched chunk instead of scanning the entire floor.
 */
class DoorIndicatorOverlay {
public:
  DoorIndicatorOverlay() = default;

  void render(ImDrawList *draw_list,
              const Domain::ICoordinateTransformer &camera,
              const Domain::ChunkedMap *map,
              const Services::ClientDataService *client_data,
              const Brushes::BrushRegistry *brush_registry, int16_t floor,
              bool highlight_locked_doors, bool show_as_minimap);

  void clearCache() noexcept;

private:
  struct CachedDoorIndicator {
    int32_t x = 0;
    int32_t y = 0;
    uint8_t anchor = 0; // 0 = center, 1 = west midpoint, 2 = north midpoint
    bool locked = false;
  };

  struct CachedChunkDoors {
    uint32_t content_version = 0;
    std::vector<CachedDoorIndicator> doors;
  };

  void rebuildChunkCache(const Domain::Chunk &chunk,
                         CachedChunkDoors &entry,
                         const Services::ClientDataService *client_data,
                         const Brushes::BrushRegistry *brush_registry);

  const Domain::ChunkedMap *cached_map_ = nullptr;
  int16_t cached_floor_ = -1;
  const Services::ClientDataService *cached_client_data_ = nullptr;
  const Brushes::BrushRegistry *cached_brush_registry_ = nullptr;
  uint64_t cached_registry_epoch_ = 0;
  std::vector<Domain::Chunk *> chunk_buffer_;
  std::unordered_map<uint64_t, CachedChunkDoors> chunk_doors_;
};

} // namespace MapEditor::Rendering
