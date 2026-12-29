#pragma once

#include "Domain/Tile.h"
#include "Services/Zones/TileFlagClusters.h"
#include <cstdint>
#include <imgui.h>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class ICoordinateTransformer;
} // namespace MapEditor::Domain

namespace MapEditor::Rendering {

struct TileFlagRenderOptions {
  bool show_special_tiles = false;
  bool show_zone_borders = false;
  bool always_show_zones = true;
};

class TileFlagOverlay {
public:
  TileFlagOverlay() = default;

  void render(ImDrawList *draw_list,
              const Domain::ICoordinateTransformer &camera,
              const Domain::ChunkedMap *map, int16_t floor,
              const TileFlagRenderOptions &opts);

  static void drawTileFlagsWash(ImDrawList *draw_list, ImVec2 tl, ImVec2 br,
                                Domain::TileFlag flags);

private:
  std::vector<Domain::Chunk *> chunk_buffer_;
  std::vector<Services::Zones::VisibleFlagTile> visible_tiles_;
  std::vector<uint8_t> mask_grid_;
  Services::Zones::TileFlagClusters cluster_finder_;
};

} // namespace MapEditor::Rendering
